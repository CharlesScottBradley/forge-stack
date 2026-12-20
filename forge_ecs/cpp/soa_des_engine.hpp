#pragma once

#include "brick_catalog.hpp"
#include "fir/types.hpp"
#include "spatial_checker.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace forge_ecs {

struct PartDemand {
    std::string part_id;
    int annual_qty = 1000;
    double due_lead_hours = 168.0;       // 7-day SLA default
    double raw_material_usd = 45.0;
    double late_penalty_usd = 120.0;
    double scrap_cost_usd = 180.0;
    double base_rework_prob = 0.04;
    double unrecoverable_scrap_prob = 0.008;
    bool is_npi = false;
};

enum class CrisisType : uint8_t {
    None = 0,
    MachinesOffline,
    DemandSurge,
    VendorBatchStorm,
    PowerBrownout
};

struct CrisisSpec {
    CrisisType type = CrisisType::None;
    std::string name = "Baseline";
    double start_day = 90.0;
    double end_day = 150.0;
    int offline_machines = 0;       // For MachinesOffline
    double demand_multiplier = 1.0; // For DemandSurge
    double rework_multiplier = 1.0; // For VendorBatchStorm
    double power_cap_ratio = 1.0;   // For PowerBrownout (e.g. 0.70)
};

struct SimConfig {
    int horizon_days = 365;
    int shifts_per_day = 2;              // 1, 2, or 3 (8h shifts)
    int operating_days_per_year = 260;
    double capex_amort_years = 5.0;
    double rework_cycle_min = 35.0;
    double main_line_rework_penalty_min = 45.0; // Setup penalty when no Rework_OffRamp exists
    double npi_preempt_setup_min = 90.0;        // Changeover penalty when NPI preempts serial line
    double vendor_batch_prob = 0.03;            // Correlated lot defect rate
    double vendor_batch_rework_mult = 4.0;
    double agv_speed_m_per_min = 45.0;
    bool deterministic_cycle = false;           // False = lognormal/exp stochastic; True = exact deterministic
    bool enable_breakdowns = true;
    bool enable_changeovers = true;             // Sequence-dependent SKU setup changeovers (last_part_idx)
    bool enable_wip_blocking = true;            // Enforce finite WIP buffer_capacity_parts with upstream blocking
    bool enable_operator_pool = true;           // Shared operator token pool for setups & manual stations
    bool enable_batching = true;                // Multi-part batch accumulation for furnace/heat-treat/NDT
    int default_local_buffer_parts = 4;         // Local machine-side input buffer slots when no Buffer_Rack is allocated
    int operators_per_station = 2;              // Operator tokens per Operator_Station brick
    bool record_trace = false;                  // Capture per-operation event trace for causality unit tests
    uint64_t seed = 42;
};

struct OpTraceEntry {
    int job_idx = 0;
    int part_idx = 0;
    int op_idx = 0;
    int station_idx = -1;
    double arrival_min = 0.0;
    double start_min = 0.0;
    double finish_min = 0.0;
};

struct StationStats {
    std::string instance_id;
    std::string sku;
    fir::BrickClass brick_class = fir::BrickClass::HMC_5Axis;
    double utilization = 0.0;
    double downtime_ratio = 0.0;
    int jobs_processed = 0;
    double avg_queue_wait_min = 0.0;
};

struct SimResult {
    std::string scenario_name;
    double sim_wall_ms = 0.0;
    int total_jobs_released = 0;
    int total_jobs_completed = 0;
    int total_jobs_scrapped = 0;
    int total_jobs_reworked = 0;
    int on_time_jobs = 0;
    double throughput_parts_per_yr = 0.0;
    double otd_rate = 0.0;
    double mean_lead_time_hours = 0.0;
    double p95_lead_time_hours = 0.0;
    double mean_wip = 0.0;
    double factory_oee = 0.0;
    double total_capex_usd = 0.0;
    double annual_opex_usd = 0.0;
    double annual_material_usd = 0.0;
    double annual_penalty_usd = 0.0;
    double unit_cost_usd = 0.0;
    double bottleneck_utilization = 0.0;
    std::string bottleneck_station;
    bool spatial_valid = true;
    // v3.1 Shop-floor constraint telemetry
    double total_changeover_min = 0.0;
    int changeover_count = 0;
    int blocked_events = 0;
    double total_blocked_min = 0.0;
    double operator_wait_min = 0.0;
    int batches_processed = 0;
    std::vector<StationStats> stations;
    std::vector<OpTraceEntry> op_trace;
};

struct PortfolioResult {
    double total_wall_ms = 0.0;
    double expected_unit_cost_usd = 0.0;
    double worst_case_otd = 1.0;
    double mean_otd = 0.0;
    double mean_oee = 0.0;
    double cvar95_unit_cost_usd = 0.0;
    double total_capex_usd = 0.0;
    bool spatial_valid = true;
    double composite_score = 0.0; // Higher is better (RLVR / optimizer objective)
    std::vector<SimResult> scenarios;
};

// Exact single-scenario C++20 SoA discrete-event simulation
SimResult simulate_factory(
    const fir::FactoryGraph& fg,
    const std::vector<PartDemand>& demands,
    const BrickCatalog& catalog,
    const SimConfig& cfg = SimConfig{},
    const CrisisSpec& crisis = CrisisSpec{});

// Multi-scenario parallel batch stress-test & CapEx hedging portfolio evaluator
PortfolioResult evaluate_factory_portfolio(
    const fir::FactoryGraph& fg,
    const std::vector<PartDemand>& demands,
    const BrickCatalog& catalog,
    const SimConfig& cfg = SimConfig{},
    const std::vector<CrisisSpec>& crises = {});

// Exact classical queueing-theory verification kernel (M/M/c Erlang-C & tandem Jackson network)
// Used for Gate 2A analytical drift proof (0.0% silent KPI drift vs theoretical E[W], E[L], rho).
struct QueueVerifyResult {
    int servers = 1;
    double arrival_rate_per_hr = 0.0;
    double service_rate_per_hr = 0.0;
    double theoretical_rho = 0.0;
    double simulated_rho = 0.0;
    double theoretical_wq_hr = 0.0;
    double simulated_wq_hr = 0.0;
    double theoretical_l = 0.0;
    double simulated_l = 0.0;
    double little_law_rel_err = 0.0;
    double rho_rel_err = 0.0;
    double wq_rel_err = 0.0;
    double sim_wall_ms = 0.0;
};

QueueVerifyResult verify_mmc_queue(
    int servers,
    double arrival_rate_per_hr,
    double service_rate_per_hr,
    int num_jobs,
    uint64_t seed = 1337);

// Fast C++20 Simulated Annealing + Bottleneck-Expansion baseline optimizer (for Gate 2B & live <2s crisis re-opt)
struct OptimizeResult {
    fir::FactoryGraph best_factory;
    PortfolioResult best_portfolio;
    int evaluations = 0;
    double opt_wall_ms = 0.0;
};

OptimizeResult optimize_factory_sa(
    const fir::FactoryGraph& initial,
    const std::vector<PartDemand>& demands,
    const BrickCatalog& catalog,
    const SimConfig& cfg,
    const std::vector<CrisisSpec>& crises,
    double max_capex_usd = 12000000.0,
    int iterations = 60,
    uint64_t seed = 99);

} // namespace forge_ecs
