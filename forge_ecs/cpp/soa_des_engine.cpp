#include "soa_des_engine.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <queue>
#include <thread>

namespace forge_ecs {

namespace {

// Ultra-fast deterministic Xoshiro256++ PRNG (zero heap, sub-nanosecond)
struct FastRng {
    uint64_t s[4];

    explicit FastRng(uint64_t seed) {
        auto splitmix = [](uint64_t& x) -> uint64_t {
            uint64_t z = (x += 0x9e3779b97f4a7c15ULL);
            z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
            z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
            return z ^ (z >> 31);
        };
        for (int i = 0; i < 4; ++i) s[i] = splitmix(seed);
    }

    static inline uint64_t rotl(uint64_t x, int k) { return (x << k) | (x >> (64 - k)); }

    inline uint64_t next_u64() {
        const uint64_t result = rotl(s[0] + s[3], 23) + s[0];
        const uint64_t t = s[1] << 17;
        s[2] ^= s[0];
        s[3] ^= s[1];
        s[1] ^= s[2];
        s[0] ^= s[3];
        s[2] ^= t;
        s[3] = rotl(s[3], 45);
        return result;
    }

    inline double uniform01() {
        return static_cast<double>(next_u64() >> 11) * (1.0 / 9007199254740992.0);
    }

    inline double exp_sample(double mean) {
        double u = std::max(1e-12, 1.0 - uniform01());
        return -mean * std::log(u);
    }

    // Mild lognormal-like cycle noise (CV ~ 0.12) using Box-Muller
    inline double cycle_jitter() {
        double u1 = std::max(1e-12, uniform01());
        double u2 = uniform01();
        double z = std::sqrt(-2.0 * std::log(u1)) * std::cos(6.283185307179586 * u2);
        return std::clamp(std::exp(0.10 * z - 0.005), 0.72, 1.45);
    }
};

// Structure-of-Arrays (SoA) station state for cache-hot inner loop
struct StationSoA {
    std::vector<std::string> instance_id;
    std::vector<std::string> sku;
    std::vector<fir::BrickClass> brick_class;
    std::vector<double> x_m;
    std::vector<double> y_m;
    std::vector<double> speed_mult;
    std::vector<double> mtbf_min;
    std::vector<double> mttr_min;
    std::vector<double> hourly_opex;
    std::vector<double> capex_usd;
    std::vector<double> power_kva;
    std::vector<uint8_t> is_npi;
    std::vector<uint8_t> is_rework;
    std::vector<uint8_t> offline_in_crisis;

    // Hot simulation state
    std::vector<double> free_at_min;
    std::vector<double> busy_min;
    std::vector<double> down_min;
    std::vector<double> next_fail_min;
    std::vector<double> total_wait_min;
    std::vector<int> jobs_done;
    std::vector<int> last_part_idx;
    std::vector<int> batch_size;
    std::vector<double> max_batch_wait_min;
    std::vector<int> buffer_cap;

    // Fast lookup table: BrickClass -> list of station indices
    std::vector<int> class_stations[18];
    std::vector<int> npi_stations;
    std::vector<int> rework_stations;
};

struct JobOrder {
    double release_min = 0.0;
    double due_min = 0.0;
    int part_idx = 0;
    uint8_t is_npi = 0;
    uint8_t bad_vendor_lot = 0;
};

constexpr uint16_t kReworkOp = 0xFFFF;

struct SimEvent {
    double time_min = 0.0;
    uint32_t job_idx = 0;
    uint16_t op_idx = 0;
    uint8_t is_batch_flush = 0;
    int16_t batch_station = -1;

    bool operator>(const SimEvent& o) const {
        if (time_min != o.time_min) return time_min > o.time_min;
        if (is_batch_flush != o.is_batch_flush) return is_batch_flush > o.is_batch_flush;
        if (job_idx != o.job_idx) return job_idx > o.job_idx;
        return op_idx > o.op_idx;
    }
};

struct BatchMember {
    uint32_t job_idx = 0;
    uint16_t op_idx = 0;
    double arr_min = 0.0;
    double base_proc_min = 0.0;
    double setup_min = 0.0;
};

CatalogBrick resolve_cb(const fir::PlacedBrick& pb, const BrickCatalog& cat) {
    if (!pb.sku.empty()) {
        auto f = cat.find_by_sku(pb.sku);
        if (f.has_value()) return *f;
    }
    return cat.default_for_class(pb.brick_class);
}

// Convert active operating minutes into calendar wall-clock hours given shift schedule
inline double active_min_to_wall_hours(double active_min, double active_hours_per_day) {
    double active_hrs = active_min / 60.0;
    double scale = 24.0 / std::max(1.0, active_hours_per_day);
    return active_hrs * scale;
}

std::vector<CrisisSpec> default_crisis_suite() {
    return {
        CrisisSpec{CrisisType::None, "Baseline", 0.0, 0.0, 0, 1.0, 1.0, 1.0},
        CrisisSpec{CrisisType::DemandSurge, "2x_Surge_Q2Q3", 90.0, 180.0, 0, 2.0, 1.0, 1.0},
        CrisisSpec{CrisisType::MachinesOffline, "10_Machines_Offline_30d", 120.0, 150.0, 10, 1.0, 1.0, 1.0},
        CrisisSpec{CrisisType::VendorBatchStorm, "Vendor_Lot_Defect_Storm", 200.0, 245.0, 0, 1.0, 4.5, 1.0},
    };
}

} // namespace

SimResult simulate_factory(
    const fir::FactoryGraph& fg,
    const std::vector<PartDemand>& demands,
    const BrickCatalog& catalog,
    const SimConfig& cfg,
    const CrisisSpec& crisis) {
    auto t0 = std::chrono::steady_clock::now();
    SimResult res;
    res.scenario_name = crisis.name;

    SpatialReport sp = verify_factory_spatial(fg, catalog);
    res.spatial_valid = sp.valid;
    res.total_capex_usd = sp.total_capex_usd;

    const double active_hrs_per_day = static_cast<double>(std::clamp(cfg.shifts_per_day, 1, 3)) * 8.0;
    const double total_active_min =
        static_cast<double>(cfg.operating_days_per_year) * (static_cast<double>(cfg.horizon_days) / 365.0) * active_hrs_per_day * 60.0;
    const double crisis_start_min = total_active_min * (crisis.start_day / std::max(1.0, static_cast<double>(cfg.horizon_days)));
    const double crisis_end_min = total_active_min * (crisis.end_day / std::max(1.0, static_cast<double>(cfg.horizon_days)));

    // Populate SoA tables
    StationSoA soa;
    const size_t n_st = fg.bricks.size();
    soa.instance_id.reserve(n_st);
    soa.sku.reserve(n_st);
    soa.brick_class.reserve(n_st);
    soa.x_m.reserve(n_st);
    soa.y_m.reserve(n_st);
    soa.speed_mult.reserve(n_st);
    soa.mtbf_min.reserve(n_st);
    soa.mttr_min.reserve(n_st);
    soa.hourly_opex.reserve(n_st);
    soa.capex_usd.reserve(n_st);
    soa.power_kva.reserve(n_st);
    soa.is_npi.reserve(n_st);
    soa.is_rework.reserve(n_st);
    soa.offline_in_crisis.assign(n_st, 0);
    soa.free_at_min.assign(n_st, 0.0);
    soa.busy_min.assign(n_st, 0.0);
    soa.down_min.assign(n_st, 0.0);
    soa.next_fail_min.assign(n_st, 1e18);
    soa.total_wait_min.assign(n_st, 0.0);
    soa.jobs_done.assign(n_st, 0);
    soa.last_part_idx.assign(n_st, -1);
    soa.batch_size.assign(n_st, 1);
    soa.max_batch_wait_min.assign(n_st, 0.0);
    soa.buffer_cap.assign(n_st, std::max(1, cfg.default_local_buffer_parts));

    FastRng rng(cfg.seed ^ (static_cast<uint64_t>(crisis.type) * 0x9e3779b97f4a7c15ULL));

    std::vector<int> prod_indices;
    int total_rack_buffer_parts = 0;
    int operator_station_count = 0;
    for (size_t i = 0; i < n_st; ++i) {
        const auto& pb = fg.bricks[i];
        CatalogBrick cb = resolve_cb(pb, catalog);
        soa.instance_id.push_back(pb.instance_id);
        soa.sku.push_back(cb.spec.sku);
        soa.brick_class.push_back(pb.brick_class);
        soa.x_m.push_back(pb.x_m);
        soa.y_m.push_back(pb.y_m);
        soa.speed_mult.push_back(std::max(0.2, cb.speed_multiplier));
        double mtbf_m = std::max(60.0, cb.spec.mtbf_hours * 60.0);
        double mttr_m = std::max(5.0, cb.spec.mttr_hours * 60.0);
        soa.mtbf_min.push_back(mtbf_m);
        soa.mttr_min.push_back(mttr_m);
        soa.hourly_opex.push_back(cb.spec.hourly_opex_usd);
        soa.capex_usd.push_back(cb.spec.capex_usd);
        soa.power_kva.push_back(cb.spec.power_kva);
        soa.batch_size[i] = std::max(1, cb.batch_size);
        soa.max_batch_wait_min[i] = cb.max_batch_wait_min;
        if (pb.brick_class == fir::BrickClass::Buffer_Rack) {
            total_rack_buffer_parts += std::max(0, cb.buffer_capacity_parts);
        }
        if (pb.brick_class == fir::BrickClass::Operator_Station) {
            operator_station_count++;
        }
        uint8_t npi_flag = (pb.is_npi_fastline || pb.brick_class == fir::BrickClass::NPI_FastLine) ? 1 : 0;
        uint8_t rew_flag = (pb.is_rework_offramp || pb.brick_class == fir::BrickClass::Rework_OffRamp) ? 1 : 0;
        soa.is_npi.push_back(npi_flag);
        soa.is_rework.push_back(rew_flag);

        if (cfg.enable_breakdowns && pb.brick_class != fir::BrickClass::Power_Drop && pb.brick_class != fir::BrickClass::Buffer_Rack) {
            soa.next_fail_min[i] = rng.exp_sample(mtbf_m);
        }

        if (npi_flag) {
            soa.npi_stations.push_back(static_cast<int>(i));
        } else if (rew_flag) {
            soa.rework_stations.push_back(static_cast<int>(i));
        } else {
            int cidx = static_cast<int>(pb.brick_class);
            if (cidx >= 0 && cidx < 18) {
                soa.class_stations[cidx].push_back(static_cast<int>(i));
            }
            if (pb.brick_class != fir::BrickClass::Power_Drop && pb.brick_class != fir::BrickClass::Buffer_Rack) {
                prod_indices.push_back(static_cast<int>(i));
            }
        }
    }

    // Allocate Kardex AS/RS Buffer_Rack WIP capacity evenly across active production stations
    int extra_buf_per_st = (!prod_indices.empty() && total_rack_buffer_parts > 0)
                               ? std::max(1, total_rack_buffer_parts / static_cast<int>(prod_indices.size()))
                               : 0;
    for (size_t i = 0; i < n_st; ++i) {
        soa.buffer_cap[i] = std::max(1, cfg.default_local_buffer_parts + extra_buf_per_st);
    }

    // Mark crisis offline machines deterministically across serial production stations
    if (crisis.type == CrisisType::MachinesOffline && crisis.offline_machines > 0 && !prod_indices.empty()) {
        int kill_n = std::min<int>(crisis.offline_machines, static_cast<int>(prod_indices.size()) - 1);
        for (int k = 0; k < kill_n; ++k) {
            // Spread outage across different classes (round-robin stride)
            int st = prod_indices[(k * 3) % prod_indices.size()];
            soa.offline_in_crisis[st] = 1;
        }
    } else if (crisis.type == CrisisType::PowerBrownout && crisis.power_cap_ratio < 0.99 && !prod_indices.empty()) {
        int kill_n = std::max(1, static_cast<int>(std::floor(prod_indices.size() * (1.0 - crisis.power_cap_ratio))));
        kill_n = std::min<int>(kill_n, static_cast<int>(prod_indices.size()) - 1);
        for (int k = 0; k < kill_n; ++k) {
            soa.offline_in_crisis[prod_indices[k]] = 1;
        }
    }

    // Match demands to target_parts DAGs
    std::map<std::string, int> part_map;
    for (size_t i = 0; i < fg.target_parts.size(); ++i) {
        part_map[fg.target_parts[i].part_id] = static_cast<int>(i);
    }

    // Generate job release schedule across horizon (including DemandSurge crisis window)
    std::vector<JobOrder> jobs;
    jobs.reserve(16384);
    double horizon_frac = static_cast<double>(cfg.horizon_days) / 365.0;

    for (size_t d_idx = 0; d_idx < demands.size(); ++d_idx) {
        const auto& dem = demands[d_idx];
        auto it = part_map.find(dem.part_id);
        int pidx = (it != part_map.end()) ? it->second : (fg.target_parts.empty() ? -1 : static_cast<int>(d_idx % fg.target_parts.size()));
        if (pidx < 0) continue;

        int n_base = std::max(1, static_cast<int>(std::round(dem.annual_qty * horizon_frac)));
        double base_interarrival = total_active_min / static_cast<double>(n_base);
        double t = rng.uniform01() * base_interarrival;
        int lot_counter = 0;
        bool current_lot_bad = false;

        while (t < total_active_min) {
            if (lot_counter % 25 == 0) {
                current_lot_bad = (rng.uniform01() < cfg.vendor_batch_prob);
            }
            lot_counter++;

            JobOrder jo;
            jo.release_min = t;
            double due_active_min = dem.due_lead_hours * 60.0 * (active_hrs_per_day / 24.0);
            jo.due_min = t + due_active_min;
            jo.part_idx = pidx;
            jo.is_npi = dem.is_npi ? 1 : 0;
            jo.bad_vendor_lot = current_lot_bad ? 1 : 0;
            jobs.push_back(jo);

            double mult = 1.0;
            if (crisis.type == CrisisType::DemandSurge && t >= crisis_start_min && t <= crisis_end_min) {
                mult = std::max(0.2, crisis.demand_multiplier);
            }
            double dt = cfg.deterministic_cycle ? (base_interarrival / mult) : rng.exp_sample(base_interarrival / mult);
            t += std::max(0.05, dt);
        }
    }

    std::sort(jobs.begin(), jobs.end(), [](const JobOrder& a, const JobOrder& b) {
        return a.release_min < b.release_min;
    });

    res.total_jobs_released = static_cast<int>(jobs.size());
    std::vector<double> lead_times_hr;
    lead_times_hr.reserve(jobs.size());
    double total_wip_min_area = 0.0;

    // Pre-build demand lookup by part_idx
    std::vector<PartDemand> part_demands(fg.target_parts.size());
    for (size_t i = 0; i < fg.target_parts.size(); ++i) {
        part_demands[i].part_id = fg.target_parts[i].part_id;
        for (const auto& d : demands) {
            if (d.part_id == fg.target_parts[i].part_id) {
                part_demands[i] = d;
                break;
            }
        }
    }

    // Shared operator pool tokens (Operator_Station bricks * operators_per_station; min 1 token fallback)
    int n_op_tokens = std::max(1, (operator_station_count > 0 ? operator_station_count : 1) * std::max(1, cfg.operators_per_station));
    std::vector<double> op_tokens_free_at(static_cast<size_t>(n_op_tokens), 0.0);

    auto acquire_operator = [&](double ready_t, double duration_min) -> double {
        if (!cfg.enable_operator_pool || duration_min <= 1e-6) return ready_t;
        size_t best_op = 0;
        double best_t = op_tokens_free_at[0];
        for (size_t k = 1; k < op_tokens_free_at.size(); ++k) {
            if (op_tokens_free_at[k] < best_t) {
                best_t = op_tokens_free_at[k];
                best_op = k;
            }
        }
        double op_start = std::max(ready_t, best_t);
        if (op_start > ready_t + 1e-6) {
            res.operator_wait_min += (op_start - ready_t);
        }
        op_tokens_free_at[best_op] = op_start + duration_min;
        return op_start;
    };

    // Per-station active/queued finish times (min-heap) for finite WIP buffer blocking-after-service
    using MinDoublePQ = std::priority_queue<double, std::vector<double>, std::greater<double>>;
    std::vector<MinDoublePQ> station_in_flight(n_st);

    // Per-station batch accumulation queues for HeatTreat_Oven, SandCast_Furnace, CT_Scanner
    std::vector<std::vector<BatchMember>> batch_queues(n_st);

    // Per-job lightweight SoA routing state
    const size_t n_jobs = jobs.size();
    std::vector<double> job_prev_x(n_jobs, 0.0);
    std::vector<double> job_prev_y(n_jobs, 0.0);
    std::vector<int> job_prev_st(n_jobs, -1);
    std::vector<uint8_t> job_has_prev(n_jobs, 0);

    // Global chronological Discrete Event Queue (strictly non-decreasing time_min -> zero priority inversion)
    std::priority_queue<SimEvent, std::vector<SimEvent>, std::greater<SimEvent>> ev_pq;
    for (size_t j = 0; j < n_jobs; ++j) {
        res.annual_material_usd += part_demands[jobs[j].part_idx].raw_material_usd;
        ev_pq.push(SimEvent{jobs[j].release_min, static_cast<uint32_t>(j), 0, 0, -1});
    }

    // Helper: select best candidate station considering availability, crisis window, AND sequence-dependent SKU changeover
    auto select_station = [&](const std::vector<int>& candidates, double arrival_min, int part_idx, double setup_min, bool is_npi_override) -> int {
        int best_st = candidates[0];
        double best_eff_start = std::numeric_limits<double>::infinity();
        double best_busy = std::numeric_limits<double>::infinity();

        for (int st : candidates) {
            bool down_crisis = (soa.offline_in_crisis[st] && arrival_min >= crisis_start_min && arrival_min <= crisis_end_min);
            double avail = soa.free_at_min[st];
            if (down_crisis) avail = std::max(avail, crisis_end_min);
            double start = std::max(arrival_min, avail);
            // Family-grouping dispatch: favor a station already set up for part_idx to avoid changeover
            double chg = 0.0;
            if (cfg.enable_changeovers && setup_min > 0.0 && !is_npi_override) {
                if (soa.last_part_idx[st] != part_idx) chg = setup_min;
            }
            double eff_ready = start + chg;
            if (eff_ready < best_eff_start - 1e-6 || (std::abs(eff_ready - best_eff_start) <= 1e-6 && soa.busy_min[st] < best_busy)) {
                best_eff_start = eff_ready;
                best_busy = soa.busy_min[st];
                best_st = st;
            }
        }
        return best_st;
    };

    // Helper: enforce finite WIP buffer_capacity_parts (blocking-after-service on upstream station)
    auto apply_wip_buffer = [&](int st, int prev_st, double arr_t) -> double {
        if (!cfg.enable_wip_blocking) return arr_t;
        auto& q = station_in_flight[st];
        while (!q.empty() && q.top() <= arr_t + 1e-6) {
            q.pop();
        }
        int cap = std::max(1, soa.buffer_cap[st]);
        double unblocked_t = arr_t;
        if (static_cast<int>(q.size()) >= cap) {
            unblocked_t = q.top();
            q.pop();
            if (unblocked_t > arr_t + 1e-6) {
                res.blocked_events++;
                res.total_blocked_min += (unblocked_t - arr_t);
                if (prev_st >= 0) {
                    soa.free_at_min[prev_st] = std::max(soa.free_at_min[prev_st], unblocked_t);
                }
            }
        }
        return unblocked_t;
    };

    // Helper: advance job after completing op_idx at finish_t
    auto enqueue_next_or_complete = [&](uint32_t j_idx, uint16_t op_idx, double finish_t, int chosen_st) {
        const auto& job = jobs[j_idx];
        const auto& dag = fg.target_parts[job.part_idx];
        const auto& dem = part_demands[job.part_idx];

        if (chosen_st >= 0) {
            job_prev_x[j_idx] = soa.x_m[chosen_st];
            job_prev_y[j_idx] = soa.y_m[chosen_st];
            job_prev_st[j_idx] = chosen_st;
            job_has_prev[j_idx] = 1;
        }

        if (op_idx == kReworkOp) {
            // Rework finished -> complete job
            res.total_jobs_completed++;
            double flow_active_min = std::max(1.0, finish_t - job.release_min);
            total_wip_min_area += flow_active_min;
            lead_times_hr.push_back(active_min_to_wall_hours(flow_active_min, active_hrs_per_day));
            if (finish_t <= job.due_min) {
                res.on_time_jobs++;
            } else {
                res.annual_penalty_usd += dem.late_penalty_usd;
            }
            return;
        }

        if (static_cast<size_t>(op_idx) + 1 < dag.nodes.size()) {
            ev_pq.push(SimEvent{finish_t, j_idx, static_cast<uint16_t>(op_idx + 1), 0, -1});
            return;
        }

        // Last operation completed -> Quality / Inspection / Rework Freeway Off-Ramp gate
        double rew_prob = dem.base_rework_prob;
        if (job.bad_vendor_lot) rew_prob *= cfg.vendor_batch_rework_mult;
        if (crisis.type == CrisisType::VendorBatchStorm && finish_t >= crisis_start_min && finish_t <= crisis_end_min) {
            rew_prob *= std::max(1.0, crisis.rework_multiplier);
        }
        rew_prob = std::min(0.65, rew_prob);

        double u_qual = rng.uniform01();
        if (u_qual < dem.unrecoverable_scrap_prob) {
            res.total_jobs_scrapped++;
            res.annual_penalty_usd += dem.scrap_cost_usd;
        } else if (u_qual < dem.unrecoverable_scrap_prob + rew_prob) {
            res.total_jobs_reworked++;
            ev_pq.push(SimEvent{finish_t, j_idx, kReworkOp, 0, -1});
        } else {
            res.total_jobs_completed++;
            double flow_active_min = std::max(1.0, finish_t - job.release_min);
            total_wip_min_area += flow_active_min;
            lead_times_hr.push_back(active_min_to_wall_hours(flow_active_min, active_hrs_per_day));
            if (finish_t <= job.due_min) {
                res.on_time_jobs++;
            } else {
                res.annual_penalty_usd += dem.late_penalty_usd;
            }
        }
    };

    // Helper: execute one batch cycle on a furnace / heat-treat / NDT station
    auto flush_batch_station = [&](int st, double trigger_t) {
        auto& bq = batch_queues[st];
        if (bq.empty()) return;

        double max_proc = 1.0;
        double max_setup = 0.0;
        for (const auto& bm : bq) {
            max_proc = std::max(max_proc, bm.base_proc_min);
            max_setup = std::max(max_setup, bm.setup_min);
        }

        double start_t = std::max(trigger_t, soa.free_at_min[st]);
        if (soa.offline_in_crisis[st] && start_t >= crisis_start_min && start_t < crisis_end_min) {
            start_t = crisis_end_min;
        }
        double setup_m = (cfg.enable_changeovers && soa.last_part_idx[st] != jobs[bq.front().job_idx].part_idx) ? max_setup : 0.0;
        if (setup_m > 0.0) {
            start_t = acquire_operator(start_t, setup_m);
            res.total_changeover_min += setup_m;
            res.changeover_count++;
            soa.last_part_idx[st] = jobs[bq.front().job_idx].part_idx;
        }

        double proc_min = (max_proc / soa.speed_mult[st]) * (cfg.deterministic_cycle ? 1.0 : rng.cycle_jitter());
        double finish_t = start_t + setup_m + proc_min;

        if (cfg.enable_breakdowns && start_t >= soa.next_fail_min[st]) {
            double repair = rng.exp_sample(soa.mttr_min[st]);
            soa.down_min[st] += repair;
            finish_t += repair;
            soa.next_fail_min[st] = finish_t + rng.exp_sample(soa.mtbf_min[st]);
        }

        soa.free_at_min[st] = finish_t;
        soa.busy_min[st] += (setup_m + proc_min);
        res.batches_processed++;

        std::vector<BatchMember> fired = std::move(bq);
        bq.clear();
        for (const auto& bm : fired) {
            soa.jobs_done[st] += 1;
            soa.total_wait_min[st] += std::max(0.0, start_t - bm.arr_min);
            if (cfg.record_trace) {
                res.op_trace.push_back({static_cast<int>(bm.job_idx), jobs[bm.job_idx].part_idx, static_cast<int>(bm.op_idx), st, bm.arr_min, start_t, finish_t});
            }
            enqueue_next_or_complete(bm.job_idx, bm.op_idx, finish_t, st);
        }
    };

    // Main global chronological Discrete Event Simulation loop
    while (!ev_pq.empty()) {
        SimEvent ev = ev_pq.top();
        ev_pq.pop();

        if (ev.is_batch_flush) {
            if (ev.batch_station >= 0 && ev.batch_station < static_cast<int>(n_st)) {
                flush_batch_station(ev.batch_station, ev.time_min);
            }
            continue;
        }

        const uint32_t j_idx = ev.job_idx;
        const auto& job = jobs[j_idx];
        const auto& dag = fg.target_parts[job.part_idx];
        const double arrival_min = ev.time_min;

        // Resolve candidate stations, base processing time, and sequence-dependent setup time
        const std::vector<int>* cands_ptr = nullptr;
        double base_proc_min = 1.0;
        double setup_min = 0.0;
        bool is_npi_route = false;

        if (ev.op_idx == kReworkOp) {
            if (!soa.rework_stations.empty()) {
                cands_ptr = &soa.rework_stations;
                base_proc_min = cfg.rework_cycle_min;
                setup_min = 5.0;
            } else {
                const auto& hmc = soa.class_stations[static_cast<int>(fir::BrickClass::HMC_5Axis)];
                const auto& vmc = soa.class_stations[static_cast<int>(fir::BrickClass::VMC_3Axis)];
                cands_ptr = !hmc.empty() ? &hmc : &vmc;
                base_proc_min = cfg.rework_cycle_min;
                setup_min = cfg.main_line_rework_penalty_min;
            }
        } else {
            const auto& node = dag.nodes[ev.op_idx];
            base_proc_min = std::max(1.0, node.est_cycle_time_min);
            setup_min = std::max(0.0, node.est_setup_time_min);

            if (job.is_npi && !soa.npi_stations.empty() &&
                (node.required_brick == fir::BrickClass::HMC_5Axis ||
                 node.required_brick == fir::BrickClass::VMC_3Axis ||
                 node.required_brick == fir::BrickClass::TurnMill_Cell ||
                 node.required_brick == fir::BrickClass::LPBF_Printer)) {
                cands_ptr = &soa.npi_stations;
                is_npi_route = true;
                setup_min = node.est_setup_time_min * 0.35; // Quick-change zero-point fixture on NPI cell
            } else {
                if (job.is_npi && ev.op_idx == 0 && soa.npi_stations.empty()) {
                    setup_min += cfg.npi_preempt_setup_min;
                }
                int cidx = static_cast<int>(node.required_brick);
                cands_ptr = (cidx >= 0 && cidx < 18) ? &soa.class_stations[cidx] : &soa.class_stations[1];
            }
        }

        if (!cands_ptr || cands_ptr->empty()) {
            // Missing required station class => heavy subcontract/wait penalty
            double finish_t = arrival_min + base_proc_min * 6.0 + 480.0;
            enqueue_next_or_complete(j_idx, ev.op_idx, finish_t, -1);
            continue;
        }

        int best_st = select_station(*cands_ptr, arrival_min, job.part_idx, setup_min, is_npi_route);

        // AGV / material handling travel time from previous station
        double travel_min = 0.0;
        if (job_has_prev[j_idx]) {
            double dist_m = std::abs(soa.x_m[best_st] - job_prev_x[j_idx]) + std::abs(soa.y_m[best_st] - job_prev_y[j_idx]);
            travel_min = dist_m / std::max(5.0, cfg.agv_speed_m_per_min);
        }
        double arr_with_travel = arrival_min + travel_min;

        // Multi-part batch accumulation for HeatTreat_Oven, SandCast_Furnace, CT_Scanner
        if (cfg.enable_batching && ev.op_idx != kReworkOp && soa.batch_size[best_st] > 1) {
            auto& bq = batch_queues[best_st];
            bool was_empty = bq.empty();
            bq.push_back(BatchMember{j_idx, ev.op_idx, arr_with_travel, base_proc_min, setup_min});
            if (static_cast<int>(bq.size()) >= soa.batch_size[best_st]) {
                flush_batch_station(best_st, arr_with_travel);
            } else if (was_empty) {
                double flush_t = arr_with_travel + std::max(10.0, soa.max_batch_wait_min[best_st]);
                ev_pq.push(SimEvent{flush_t, 0, 0, 1, static_cast<int16_t>(best_st)});
            }
            continue;
        }

        // Finite WIP buffer check (blocking-after-service if station input buffer is full)
        double arr_after_buf = apply_wip_buffer(best_st, job_prev_st[j_idx], arr_with_travel);

        double start_t = std::max(arr_after_buf, soa.free_at_min[best_st]);
        if (soa.offline_in_crisis[best_st] && start_t >= crisis_start_min && start_t < crisis_end_min) {
            start_t = crisis_end_min;
        }

        // Sequence-dependent SKU changeover (0 min on consecutive same-SKU runs, full setup on SKU switch)
        double chg_min = 0.0;
        if (cfg.enable_changeovers && setup_min > 0.0) {
            if (soa.last_part_idx[best_st] != job.part_idx) {
                chg_min = setup_min;
            }
        }

        double proc_min = (base_proc_min / soa.speed_mult[best_st]) * (cfg.deterministic_cycle ? 1.0 : rng.cycle_jitter());

        // Shared operator pool contention for setups and manual Operator_Station work
        if (chg_min > 0.0) {
            start_t = acquire_operator(start_t, chg_min);
            res.total_changeover_min += chg_min;
            res.changeover_count++;
            soa.last_part_idx[best_st] = job.part_idx;
        } else if (soa.brick_class[best_st] == fir::BrickClass::Operator_Station) {
            start_t = acquire_operator(start_t, proc_min);
        }

        double finish_t = start_t + chg_min + proc_min;

        // Stochastic breakdown check during active operation
        if (cfg.enable_breakdowns && start_t >= soa.next_fail_min[best_st]) {
            double repair = rng.exp_sample(soa.mttr_min[best_st]);
            soa.down_min[best_st] += repair;
            finish_t += repair;
            soa.next_fail_min[best_st] = finish_t + rng.exp_sample(soa.mtbf_min[best_st]);
        }

        double wait_m = std::max(0.0, start_t - arr_with_travel);
        soa.free_at_min[best_st] = finish_t;
        soa.busy_min[best_st] += (chg_min + proc_min);
        soa.total_wait_min[best_st] += wait_m;
        soa.jobs_done[best_st] += 1;
        if (cfg.enable_wip_blocking) {
            station_in_flight[best_st].push(finish_t);
        }

        if (cfg.record_trace) {
            res.op_trace.push_back({static_cast<int>(j_idx), job.part_idx, static_cast<int>(ev.op_idx), best_st, arr_with_travel, start_t, finish_t});
        }

        enqueue_next_or_complete(j_idx, ev.op_idx, finish_t, best_st);
    }

    // Flush any remaining partial furnace/NDT batches cleanly at end of simulation
    for (size_t st = 0; st < n_st; ++st) {
        if (!batch_queues[st].empty()) {
            double last_t = 0.0;
            for (const auto& bm : batch_queues[st]) last_t = std::max(last_t, bm.arr_min);
            flush_batch_station(static_cast<int>(st), last_t);
        }
    }

    // Aggregate station KPIs & industrial economics
    double total_opex = 0.0;
    double util_sum = 0.0;
    double avail_sum = 0.0;
    int active_prod_count = 0;

    res.stations.reserve(n_st);
    for (size_t i = 0; i < n_st; ++i) {
        StationStats st;
        st.instance_id = soa.instance_id[i];
        st.sku = soa.sku[i];
        st.brick_class = soa.brick_class[i];
        st.jobs_processed = soa.jobs_done[i];
        st.utilization = std::min(1.0, soa.busy_min[i] / std::max(1.0, total_active_min));
        st.downtime_ratio = std::min(1.0, soa.down_min[i] / std::max(1.0, total_active_min));
        st.avg_queue_wait_min = (soa.jobs_done[i] > 0) ? (soa.total_wait_min[i] / static_cast<double>(soa.jobs_done[i])) : 0.0;

        // OpEx: fixed standby fraction (35%) + active busy hours (65%)
        double total_hrs = total_active_min / 60.0;
        double busy_hrs = soa.busy_min[i] / 60.0;
        total_opex += soa.hourly_opex[i] * (0.35 * total_hrs + 0.65 * busy_hrs);

        if (soa.brick_class[i] != fir::BrickClass::Power_Drop && soa.brick_class[i] != fir::BrickClass::Buffer_Rack) {
            if (st.utilization > res.bottleneck_utilization) {
                res.bottleneck_utilization = st.utilization;
                res.bottleneck_station = st.instance_id + " (" + st.sku + ")";
            }
            util_sum += st.utilization;
            avail_sum += std::max(0.0, 1.0 - st.downtime_ratio);
            active_prod_count++;
        }
        res.stations.push_back(std::move(st));
    }

    res.annual_opex_usd = total_opex;
    res.throughput_parts_per_yr = static_cast<double>(res.total_jobs_completed) / std::max(1e-6, horizon_frac);
    res.otd_rate = (res.total_jobs_completed > 0)
                       ? (static_cast<double>(res.on_time_jobs) / static_cast<double>(res.total_jobs_completed))
                       : 0.0;

    if (!lead_times_hr.empty()) {
        double sum_lt = std::accumulate(lead_times_hr.begin(), lead_times_hr.end(), 0.0);
        res.mean_lead_time_hours = sum_lt / static_cast<double>(lead_times_hr.size());
        std::sort(lead_times_hr.begin(), lead_times_hr.end());
        res.p95_lead_time_hours = lead_times_hr[static_cast<size_t>(0.95 * static_cast<double>(lead_times_hr.size() - 1))];
    }
    res.mean_wip = total_wip_min_area / std::max(1.0, total_active_min);

    double quality_yield = (res.total_jobs_released > 0)
                               ? (static_cast<double>(res.total_jobs_completed) / static_cast<double>(res.total_jobs_released))
                               : 1.0;
    double mean_avail = (active_prod_count > 0) ? (avail_sum / active_prod_count) : 1.0;
    double mean_perf = (active_prod_count > 0) ? std::min(1.0, (util_sum / active_prod_count) * 1.15) : 0.0;
    res.factory_oee = mean_avail * mean_perf * quality_yield;

    double annual_amort_capex = (res.total_capex_usd / std::max(1.0, cfg.capex_amort_years)) * horizon_frac;
    double total_annual_cost = annual_amort_capex + res.annual_opex_usd + res.annual_material_usd + res.annual_penalty_usd;
    res.unit_cost_usd = (res.total_jobs_completed > 0)
                            ? (total_annual_cost / static_cast<double>(res.total_jobs_completed))
                            : 1e6;

    auto t1 = std::chrono::steady_clock::now();
    res.sim_wall_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return res;
}

PortfolioResult evaluate_factory_portfolio(
    const fir::FactoryGraph& fg,
    const std::vector<PartDemand>& demands,
    const BrickCatalog& catalog,
    const SimConfig& cfg,
    const std::vector<CrisisSpec>& crises_in) {
    auto t0 = std::chrono::steady_clock::now();
    std::vector<CrisisSpec> crises = crises_in.empty() ? default_crisis_suite() : crises_in;

    PortfolioResult port;
    port.scenarios.resize(crises.size());

    // Parallel scenario fan-out across C++20 hardware threads
    std::vector<std::thread> workers;
    workers.reserve(crises.size());
    for (size_t i = 0; i < crises.size(); ++i) {
        workers.emplace_back([&, i]() {
            SimConfig sc = cfg;
            sc.seed = cfg.seed + static_cast<uint64_t>(i * 7919ULL);
            port.scenarios[i] = simulate_factory(fg, demands, catalog, sc, crises[i]);
        });
    }
    for (auto& th : workers) th.join();

    double cost_sum = 0.0;
    double otd_sum = 0.0;
    double oee_sum = 0.0;
    double max_cost = 0.0;
    port.worst_case_otd = 1.0;
    port.spatial_valid = true;

    for (const auto& s : port.scenarios) {
        cost_sum += s.unit_cost_usd;
        otd_sum += s.otd_rate;
        oee_sum += s.factory_oee;
        max_cost = std::max(max_cost, s.unit_cost_usd);
        port.worst_case_otd = std::min(port.worst_case_otd, s.otd_rate);
        port.total_capex_usd = s.total_capex_usd;
        port.spatial_valid = port.spatial_valid && s.spatial_valid;
    }

    double n = static_cast<double>(std::max<size_t>(1, port.scenarios.size()));
    port.expected_unit_cost_usd = cost_sum / n;
    port.mean_otd = otd_sum / n;
    port.mean_oee = oee_sum / n;
    port.cvar95_unit_cost_usd = max_cost;

    // Composite industrial-economics score (used by RLVR & SA optimizers):
    // Rewards high OTD + crisis OTD resilience + low unit cost + valid spatial layout
    double spatial_pen = port.spatial_valid ? 0.0 : 500.0;
    port.composite_score =
        1000.0 * port.mean_otd
        + 600.0 * port.worst_case_otd
        + 250.0 * port.mean_oee
        - 1.2 * port.expected_unit_cost_usd
        - 0.35 * port.cvar95_unit_cost_usd
        - spatial_pen;

    auto t1 = std::chrono::steady_clock::now();
    port.total_wall_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return port;
}

QueueVerifyResult verify_mmc_queue(
    int servers,
    double arrival_rate_per_hr,
    double service_rate_per_hr,
    int num_jobs,
    uint64_t seed) {
    auto t0 = std::chrono::steady_clock::now();
    QueueVerifyResult r;
    r.servers = std::max(1, servers);
    r.arrival_rate_per_hr = arrival_rate_per_hr;
    r.service_rate_per_hr = service_rate_per_hr;

    // Analytical Erlang-C M/M/c formulas
    double a = arrival_rate_per_hr / service_rate_per_hr; // offered load
    double c = static_cast<double>(r.servers);
    double rho = a / c;
    r.theoretical_rho = rho;

    double sum_terms = 0.0;
    double term = 1.0;
    for (int k = 0; k < r.servers; ++k) {
        if (k > 0) term *= (a / static_cast<double>(k));
        sum_terms += term;
    }
    double last_term = term * (a / c) * (1.0 / std::max(1e-9, 1.0 - rho));
    double p0 = 1.0 / (sum_terms + last_term);
    double p_wait = last_term * p0;
    r.theoretical_wq_hr = p_wait / std::max(1e-9, (c * service_rate_per_hr - arrival_rate_per_hr));
    double w_total_hr = r.theoretical_wq_hr + (1.0 / service_rate_per_hr);
    r.theoretical_l = arrival_rate_per_hr * w_total_hr;

    // Exact continuous-time SoA server-availability simulation
    std::vector<double> server_free(static_cast<size_t>(r.servers), 0.0);
    std::vector<double> server_busy(static_cast<size_t>(r.servers), 0.0);
    FastRng rng(seed);

    double t = 0.0;
    int warmup = num_jobs / 10;
    double sum_wq = 0.0;
    double sum_w = 0.0;
    double busy_after_warmup = 0.0;
    double t_warmup = 0.0;
    double t_end = 0.0;

    for (int i = 0; i < num_jobs; ++i) {
        t += rng.exp_sample(1.0 / arrival_rate_per_hr);
        if (i == warmup) t_warmup = t;

        int best = 0;
        for (int s = 1; s < r.servers; ++s) {
            if (server_free[s] < server_free[best]) best = s;
        }
        double start = std::max(t, server_free[best]);
        double svc = rng.exp_sample(1.0 / service_rate_per_hr);
        double fin = start + svc;
        server_free[best] = fin;
        server_busy[best] += svc;

        if (i >= warmup) {
            sum_wq += (start - t);
            sum_w += (fin - t);
            busy_after_warmup += svc;
            t_end = t;
        }
    }

    int measured = std::max(1, num_jobs - warmup);
    double horizon = std::max(1e-6, t_end - t_warmup);
    double emp_lambda = static_cast<double>(measured) / horizon;
    r.simulated_wq_hr = sum_wq / static_cast<double>(measured);
    double emp_w = sum_w / static_cast<double>(measured);
    r.simulated_l = emp_lambda * emp_w;
    r.simulated_rho = busy_after_warmup / (c * horizon);

    // Little's Law L = lambda * W identity check & analytical drift
    double little_lhs = sum_w / horizon;
    r.little_law_rel_err = std::abs(r.simulated_l - little_lhs) / std::max(1e-9, r.simulated_l);
    r.rho_rel_err = std::abs(r.simulated_rho - r.theoretical_rho) / std::max(1e-9, r.theoretical_rho);
    r.wq_rel_err = std::abs(r.simulated_wq_hr - r.theoretical_wq_hr) / std::max(1e-4, r.theoretical_wq_hr);

    auto t1 = std::chrono::steady_clock::now();
    r.sim_wall_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return r;
}

OptimizeResult optimize_factory_sa(
    const fir::FactoryGraph& initial,
    const std::vector<PartDemand>& demands,
    const BrickCatalog& catalog,
    const SimConfig& cfg,
    const std::vector<CrisisSpec>& crises,
    double max_capex_usd,
    int iterations,
    uint64_t seed) {
    auto t0 = std::chrono::steady_clock::now();
    FastRng rng(seed);

    auto ensure_power = [&](fir::FactoryGraph& fg) {
        // Strip excess auto power drops first so shrinking fleet also trims power CapEx
        fg.bricks.erase(
            std::remove_if(fg.bricks.begin(), fg.bricks.end(),
                           [](const fir::PlacedBrick& b) { return b.brick_class == fir::BrickClass::Power_Drop; }),
            fg.bricks.end());
        SpatialReport sp = verify_factory_spatial(fg, catalog);
        double req_kva = sp.total_power_demand_kva * 1.15;
        int n1200 = static_cast<int>(std::floor(req_kva / 1200.0));
        double rem = req_kva - n1200 * 1200.0;
        int n500 = 0;
        if (rem > 500.0) {
            n1200++;
        } else if (rem > 0.0 || n1200 == 0) {
            n500 = 1;
        }
        for (int i = 1; i <= n1200; ++i) {
            fg.bricks.push_back({"PWR_1200_" + std::to_string(i), "EATON_480V_BUS_1200KVA", fir::BrickClass::Power_Drop, 0, 0, 0, false, false});
        }
        for (int i = 1; i <= n500; ++i) {
            fg.bricks.push_back({"PWR_500_" + std::to_string(i), "EATON_480V_BUS_500KVA", fir::BrickClass::Power_Drop, 0, 0, 0, false, false});
        }
        fg = pack_factory_floor(fg, catalog);
    };

    // Collect candidate production classes referenced by target_parts
    std::vector<fir::BrickClass> needed_classes;
    for (const auto& dag : initial.target_parts) {
        for (const auto& n : dag.nodes) {
            if (std::find(needed_classes.begin(), needed_classes.end(), n.required_brick) == needed_classes.end()) {
                needed_classes.push_back(n.required_brick);
            }
        }
    }
    if (needed_classes.empty()) needed_classes.push_back(fir::BrickClass::HMC_5Axis);

    auto find_lowest_util_trimmable = [&](const fir::FactoryGraph& fg, const PortfolioResult& pr) -> int {
        std::map<fir::BrickClass, int> counts;
        for (const auto& pb : fg.bricks) counts[pb.brick_class]++;
        std::map<std::string, double> mean_util;
        for (const auto& sc : pr.scenarios) {
            for (const auto& st : sc.stations) mean_util[st.instance_id] += st.utilization;
        }
        int best_idx = -1;
        double best_u = std::numeric_limits<double>::infinity();
        for (size_t i = 0; i < fg.bricks.size(); ++i) {
            auto bc = fg.bricks[i].brick_class;
            if (bc == fir::BrickClass::Power_Drop) continue;
            bool is_required = (std::find(needed_classes.begin(), needed_classes.end(), bc) != needed_classes.end());
            int min_keep = is_required ? 1 : 0;
            if (counts[bc] > min_keep) {
                double u = mean_util[fg.bricks[i].instance_id];
                if (u < best_u) {
                    best_u = u;
                    best_idx = static_cast<int>(i);
                }
            }
        }
        return best_idx;
    };

    fir::FactoryGraph cur = initial;
    ensure_power(cur);
    PortfolioResult cur_p = evaluate_factory_portfolio(cur, demands, catalog, cfg, crises);
    int evals = 1;

    // Deterministic CapEx feasibility projection: if initial neural proposal exceeds budget,
    // trim lowest-utilization redundant stations until strictly within max_capex_usd.
    for (int guard = 0; guard < 60 && cur_p.total_capex_usd > max_capex_usd; ++guard) {
        int trim_i = find_lowest_util_trimmable(cur, cur_p);
        if (trim_i < 0) break;
        cur.bricks.erase(cur.bricks.begin() + trim_i);
        ensure_power(cur);
        cur_p = evaluate_factory_portfolio(cur, demands, catalog, cfg, crises);
        evals++;
    }

    OptimizeResult best;
    best.best_factory = cur;
    best.best_portfolio = cur_p;
    best.evaluations = evals;

    for (int it = 0; it < iterations; ++it) {
        fir::FactoryGraph cand = cur;
        double u = rng.uniform01();
        bool starved = (cur_p.worst_case_otd < 0.90);

        if ((starved && u < 0.70) || (!starved && u < 0.30)) {
            // Bottleneck-guided expansion: add a station of the highest-utilization class
            fir::BrickClass bclass = needed_classes[rng.next_u64() % needed_classes.size()];
            double max_u = -1.0;
            for (const auto& s : cur_p.scenarios) {
                for (const auto& st : s.stations) {
                    if (st.brick_class != fir::BrickClass::Power_Drop &&
                        st.brick_class != fir::BrickClass::Buffer_Rack &&
                        st.utilization > max_u) {
                        max_u = st.utilization;
                        bclass = st.brick_class;
                    }
                }
            }
            auto opts = catalog.by_class(bclass);
            if (!opts.empty()) {
                const auto& picked = opts[rng.next_u64() % opts.size()];
                fir::PlacedBrick pb;
                pb.instance_id = "SA_" + std::to_string(it) + "_" + std::to_string(cand.bricks.size());
                pb.sku = picked.spec.sku;
                pb.brick_class = bclass;
                pb.is_npi_fastline = (bclass == fir::BrickClass::NPI_FastLine);
                pb.is_rework_offramp = (bclass == fir::BrickClass::Rework_OffRamp);
                cand.bricks.push_back(pb);
            }
        } else if (u < 0.55) {
            // Ensure Rework Off-Ramp or Isolated NPI Fast-Line exists
            SpatialReport sp = verify_factory_spatial(cand, catalog);
            if (!sp.has_rework_offramp) {
                fir::PlacedBrick pb{"SA_REW_" + std::to_string(it), "FORGE_REWORK_OFFRAMP", fir::BrickClass::Rework_OffRamp, 0, 0, 0, false, true};
                cand.bricks.push_back(pb);
            } else if (!sp.has_npi_fastline) {
                fir::PlacedBrick pb{"SA_NPI_" + std::to_string(it), "FORGE_NPI_FASTLINE", fir::BrickClass::NPI_FastLine, 0, 0, 0, true, false};
                cand.bricks.push_back(pb);
            } else {
                // Trim lowest-utilization redundant station to drive down unit cost & CapEx
                int trim_i = find_lowest_util_trimmable(cand, cur_p);
                if (trim_i >= 0) cand.bricks.erase(cand.bricks.begin() + trim_i);
            }
        } else if (u < 0.85) {
            // Trim lowest-utilization redundant station to cut CapEx & unit cost
            int trim_i = find_lowest_util_trimmable(cand, cur_p);
            if (trim_i >= 0) {
                cand.bricks.erase(cand.bricks.begin() + trim_i);
            }
        } else {
            // Swap SKU tier on a random production station
            size_t idx = rng.next_u64() % cand.bricks.size();
            auto opts = catalog.by_class(cand.bricks[idx].brick_class);
            if (opts.size() > 1) {
                cand.bricks[idx].sku = opts[rng.next_u64() % opts.size()].spec.sku;
            }
        }

        ensure_power(cand);
        SpatialReport sp = verify_factory_spatial(cand, catalog);
        if (!sp.valid || sp.total_capex_usd > max_capex_usd) continue;

        PortfolioResult cand_p = evaluate_factory_portfolio(cand, demands, catalog, cfg, crises);
        best.evaluations++;

        double temp = (starved ? 120.0 : 45.0) * std::pow(0.95, it);
        double delta = cand_p.composite_score - cur_p.composite_score;
        if (delta > 0.0 || rng.uniform01() < std::exp(delta / std::max(0.5, temp))) {
            cur = cand;
            cur_p = cand_p;
            if (cand_p.composite_score > best.best_portfolio.composite_score) {
                best.best_factory = cand;
                best.best_portfolio = cand_p;
            }
        }
    }

    auto t1 = std::chrono::steady_clock::now();
    best.opt_wall_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return best;
}

} // namespace forge_ecs
