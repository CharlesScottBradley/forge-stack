#include "brick_catalog.hpp"
#include "fir/json_io.hpp"
#include "soa_des_engine.hpp"
#include "spatial_checker.hpp"
#include "usd_exporter.hpp"

#include <chrono>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

using json = nlohmann::json;

namespace {

std::vector<forge_ecs::PartDemand> demands_from_json(const json& j) {
    std::vector<forge_ecs::PartDemand> out;
    if (!j.is_array()) return out;
    for (const auto& dj : j) {
        forge_ecs::PartDemand d;
        d.part_id = dj.value("part_id", "");
        d.annual_qty = dj.value("annual_qty", 1000);
        d.due_lead_hours = dj.value("due_lead_hours", 168.0);
        d.raw_material_usd = dj.value("raw_material_usd", 45.0);
        d.late_penalty_usd = dj.value("late_penalty_usd", 120.0);
        d.scrap_cost_usd = dj.value("scrap_cost_usd", 180.0);
        d.base_rework_prob = dj.value("base_rework_prob", 0.04);
        d.unrecoverable_scrap_prob = dj.value("unrecoverable_scrap_prob", 0.008);
        d.is_npi = dj.value("is_npi", false);
        out.push_back(std::move(d));
    }
    return out;
}

json sim_result_to_json(const forge_ecs::SimResult& r) {
    json stations = json::array();
    for (const auto& s : r.stations) {
        stations.push_back(json{
            {"instance_id", s.instance_id},
            {"sku", s.sku},
            {"brick_class", fir::to_string(s.brick_class)},
            {"utilization", s.utilization},
            {"downtime_ratio", s.downtime_ratio},
            {"jobs_processed", s.jobs_processed},
            {"avg_queue_wait_min", s.avg_queue_wait_min}
        });
    }
    return json{
        {"scenario_name", r.scenario_name},
        {"sim_wall_ms", r.sim_wall_ms},
        {"total_jobs_released", r.total_jobs_released},
        {"total_jobs_completed", r.total_jobs_completed},
        {"total_jobs_scrapped", r.total_jobs_scrapped},
        {"total_jobs_reworked", r.total_jobs_reworked},
        {"on_time_jobs", r.on_time_jobs},
        {"throughput_parts_per_yr", r.throughput_parts_per_yr},
        {"otd_rate", r.otd_rate},
        {"mean_lead_time_hours", r.mean_lead_time_hours},
        {"p95_lead_time_hours", r.p95_lead_time_hours},
        {"mean_wip", r.mean_wip},
        {"factory_oee", r.factory_oee},
        {"total_capex_usd", r.total_capex_usd},
        {"annual_opex_usd", r.annual_opex_usd},
        {"annual_material_usd", r.annual_material_usd},
        {"annual_penalty_usd", r.annual_penalty_usd},
        {"unit_cost_usd", r.unit_cost_usd},
        {"bottleneck_utilization", r.bottleneck_utilization},
        {"bottleneck_station", r.bottleneck_station},
        {"spatial_valid", r.spatial_valid},
        {"total_changeover_min", r.total_changeover_min},
        {"changeover_count", r.changeover_count},
        {"blocked_events", r.blocked_events},
        {"total_blocked_min", r.total_blocked_min},
        {"operator_wait_min", r.operator_wait_min},
        {"batches_processed", r.batches_processed},
        {"stations", stations}
    };
}

json portfolio_to_json(const forge_ecs::PortfolioResult& p) {
    json sc = json::array();
    for (const auto& s : p.scenarios) sc.push_back(sim_result_to_json(s));
    return json{
        {"total_wall_ms", p.total_wall_ms},
        {"expected_unit_cost_usd", p.expected_unit_cost_usd},
        {"worst_case_otd", p.worst_case_otd},
        {"mean_otd", p.mean_otd},
        {"mean_oee", p.mean_oee},
        {"cvar95_unit_cost_usd", p.cvar95_unit_cost_usd},
        {"total_capex_usd", p.total_capex_usd},
        {"spatial_valid", p.spatial_valid},
        {"composite_score", p.composite_score},
        {"scenarios", sc}
    };
}

json spatial_to_json(const forge_ecs::SpatialReport& sp) {
    json viols = json::array();
    for (const auto& v : sp.violations) {
        viols.push_back(json{
            {"rule_id", v.rule_id},
            {"instance_a", v.instance_a},
            {"instance_b", v.instance_b},
            {"message", v.message}
        });
    }
    return json{
        {"valid", sp.valid},
        {"used_footprint_m2", sp.used_footprint_m2},
        {"shell_area_m2", sp.shell_area_m2},
        {"floor_utilization", sp.floor_utilization},
        {"total_power_demand_kva", sp.total_power_demand_kva},
        {"total_power_supply_kva", sp.total_power_supply_kva},
        {"total_capex_usd", sp.total_capex_usd},
        {"max_floor_load_kg_m2", sp.max_floor_load_kg_m2},
        {"mean_dag_travel_m", sp.mean_dag_travel_m},
        {"collision_count", sp.collision_count},
        {"out_of_bounds_count", sp.out_of_bounds_count},
        {"has_rework_offramp", sp.has_rework_offramp},
        {"has_npi_fastline", sp.has_npi_fastline},
        {"violations", viols}
    };
}

fir::FactoryGraph make_50_station_benchmark_factory(const forge_ecs::BrickCatalog& cat) {
    fir::FactoryGraph fg;
    fg.factory_id = "BENCH_50_STATION_DEFENSE";
    fg.shell_x_m = 100.0;
    fg.shell_y_m = 100.0;

    auto add_n = [&](const std::string& prefix, const std::string& sku, fir::BrickClass bc, int count, bool npi = false, bool rew = false) {
        for (int i = 1; i <= count; ++i) {
            fg.bricks.push_back(fir::PlacedBrick{prefix + "_" + std::to_string(i), sku, bc, 0, 0, 0, npi, rew});
        }
    };
    add_n("HMC", "DMG_DMU50_3G", fir::BrickClass::HMC_5Axis, 14);
    add_n("VMC", "HAAS_VF4SS", fir::BrickClass::VMC_3Axis, 6);
    add_n("TM", "MAZAK_INTEGREX_I200S", fir::BrickClass::TurnMill_Cell, 4);
    add_n("LPBF", "EOS_M290_LPBF", fir::BrickClass::LPBF_Printer, 4);
    add_n("OP", "FORGE_OP_BENCH_FIN", fir::BrickClass::Operator_Station, 8);
    add_n("CMM", "ZEISS_CONTURA_G2", fir::BrickClass::CMM_Cell, 6);
    add_n("HT", "SECO_VAC_HT_OVEN", fir::BrickClass::HeatTreat_Oven, 2);
    add_n("REW", "FORGE_REWORK_OFFRAMP", fir::BrickClass::Rework_OffRamp, 2, false, true);
    add_n("NPI", "FORGE_NPI_FASTLINE", fir::BrickClass::NPI_FastLine, 2, true, false);
    add_n("PWR", "EATON_480V_BUS_1200KVA", fir::BrickClass::Power_Drop, 2);

    // 3 multi-op defense ProcessDAGs
    fir::ProcessDAG d1;
    d1.part_id = "HOUSING_6061";
    d1.nodes = {
        {"OP10", 10, fir::ProcessType::Machining5Axis, fir::BrickClass::HMC_5Axis, 0.02, 22.0, 20.0, false, "", ""},
        {"OP20", 20, fir::ProcessType::DeburrWash, fir::BrickClass::Operator_Station, 0.05, 8.0, 5.0, false, "", ""},
        {"OP30", 30, fir::ProcessType::CMM_Inspection, fir::BrickClass::CMM_Cell, 0.01, 10.0, 5.0, false, "", ""},
    };
    d1.edges = {{"OP10", "OP20"}, {"OP20", "OP30"}};

    fir::ProcessDAG d2;
    d2.part_id = "SHROUD_PA12_AM";
    d2.nodes = {
        {"OP10", 10, fir::ProcessType::MetalAM_LPBF, fir::BrickClass::LPBF_Printer, 0.08, 38.0, 25.0, false, "", ""},
        {"OP20", 20, fir::ProcessType::DeburrWash, fir::BrickClass::Operator_Station, 0.08, 12.0, 5.0, false, "", ""},
        {"OP30", 30, fir::ProcessType::CMM_Inspection, fir::BrickClass::CMM_Cell, 0.05, 10.0, 5.0, false, "", ""},
    };
    d2.edges = {{"OP10", "OP20"}, {"OP20", "OP30"}};

    fir::ProcessDAG d3;
    d3.part_id = "VALVE_17_4PH";
    d3.nodes = {
        {"OP10", 10, fir::ProcessType::TurnMill, fir::BrickClass::TurnMill_Cell, 0.015, 28.0, 25.0, false, "", ""},
        {"OP20", 20, fir::ProcessType::HeatTreat, fir::BrickClass::HeatTreat_Oven, 0.05, 16.0, 15.0, true, "AMS 2759", ""},
        {"OP30", 30, fir::ProcessType::CMM_Inspection, fir::BrickClass::CMM_Cell, 0.01, 12.0, 5.0, false, "", ""},
    };
    d3.edges = {{"OP10", "OP20"}, {"OP20", "OP30"}};

    fg.target_parts = {d1, d2, d3};
    return forge_ecs::pack_factory_floor(fg, cat);
}

} // namespace

int main(int argc, char** argv) {
    forge_ecs::BrickCatalog catalog;

    bool do_catalog = false;
    bool do_bench = false;
    bool do_portfolio = false;
    bool do_optimize = false;
    bool do_pack = false;
    std::string factory_path;
    std::string demands_path;
    std::string usd_out;
    double max_capex = 12000000.0;
    int sa_iters = 60;
    int shifts = 2;
    uint64_t seed = 42;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--catalog") do_catalog = true;
        else if (a == "--bench-gate2a") do_bench = true;
        else if (a == "--portfolio") do_portfolio = true;
        else if (a == "--optimize") do_optimize = true;
        else if (a == "--pack") do_pack = true;
        else if (a == "--factory" && i + 1 < argc) factory_path = argv[++i];
        else if (a == "--demands" && i + 1 < argc) demands_path = argv[++i];
        else if (a == "--export-usd" && i + 1 < argc) usd_out = argv[++i];
        else if (a == "--max-capex" && i + 1 < argc) max_capex = std::stod(argv[++i]);
        else if (a == "--iters" && i + 1 < argc) sa_iters = std::stoi(argv[++i]);
        else if (a == "--shifts" && i + 1 < argc) shifts = std::stoi(argv[++i]);
        else if (a == "--seed" && i + 1 < argc) seed = std::stoull(argv[++i]);
    }

    if (do_catalog) {
        json arr = json::array();
        for (const auto& cb : catalog.all()) {
            arr.push_back(json{
                {"sku", cb.spec.sku},
                {"vendor", cb.vendor},
                {"display_name", cb.display_name},
                {"brick_class", fir::to_string(cb.spec.brick_class)},
                {"footprint_x_m", cb.spec.footprint_x_m},
                {"footprint_y_m", cb.spec.footprint_y_m},
                {"height_m", cb.height_m},
                {"clearance_m", cb.clearance_m},
                {"floor_load_kg_m2", cb.floor_load_kg_m2},
                {"power_kva", cb.spec.power_kva},
                {"power_supply_kva", cb.power_supply_kva},
                {"capex_usd", cb.spec.capex_usd},
                {"lead_time_weeks_mean", cb.spec.lead_time_weeks_mean},
                {"mtbf_hours", cb.spec.mtbf_hours},
                {"mttr_hours", cb.spec.mttr_hours},
                {"hourly_opex_usd", cb.spec.hourly_opex_usd},
                {"speed_multiplier", cb.speed_multiplier},
                {"max_tol_capability_mm", cb.max_tol_capability_mm}
            });
        }
        std::cout << arr.dump(2) << "\n";
        return 0;
    }

    if (do_bench) {
        auto fg = make_50_station_benchmark_factory(catalog);
        std::vector<forge_ecs::PartDemand> dems = {
            {"HOUSING_6061", 6000, 120.0, 42.0, 120.0, 160.0, 0.04, 0.008, false},
            {"SHROUD_PA12_AM", 1600, 144.0, 35.0, 110.0, 140.0, 0.05, 0.010, false},
            {"VALVE_17_4PH", 2200, 168.0, 68.0, 150.0, 220.0, 0.04, 0.008, false},
            {"HOUSING_6061", 250, 72.0, 55.0, 250.0, 220.0, 0.06, 0.010, true}, // NPI rush
        };
        forge_ecs::SimConfig cfg;
        cfg.shifts_per_day = 2;
        cfg.horizon_days = 365;

        // Warmup + 20 timed 1-year 50-station runs
        (void)forge_ecs::simulate_factory(fg, dems, catalog, cfg);
        std::vector<double> run_ms;
        forge_ecs::SimResult last_res;
        for (int r = 0; r < 20; ++r) {
            cfg.seed = 1000 + r;
            last_res = forge_ecs::simulate_factory(fg, dems, catalog, cfg);
            run_ms.push_back(last_res.sim_wall_ms);
        }
        double mean_ms = 0.0;
        for (double v : run_ms) mean_ms += v;
        mean_ms /= static_cast<double>(run_ms.size());

        // Analytical queueing verification (M/M/1 & M/M/4 Erlang-C)
        auto q1 = forge_ecs::verify_mmc_queue(1, 0.75, 1.0, 120000, 42);
        auto q4 = forge_ecs::verify_mmc_queue(4, 3.0, 1.0, 120000, 43);

        auto port = forge_ecs::evaluate_factory_portfolio(fg, dems, catalog, cfg);
        json out = {
            {"station_count", fg.bricks.size()},
            {"jobs_per_year", last_res.total_jobs_released},
            {"mean_1yr_50station_ms", mean_ms},
            {"realtime_speedup_factor", (365.0 * 24.0 * 3600.0 * 1000.0) / std::max(0.001, mean_ms)},
            {"portfolio_4scenarios_parallel_ms", port.total_wall_ms},
            {"mm1_rho_rel_err", q1.rho_rel_err},
            {"mm1_wq_rel_err", q1.wq_rel_err},
            {"mm1_little_law_rel_err", q1.little_law_rel_err},
            {"mm4_rho_rel_err", q4.rho_rel_err},
            {"mm4_wq_rel_err", q4.wq_rel_err},
            {"mm4_little_law_rel_err", q4.little_law_rel_err},
            {"baseline_sample", sim_result_to_json(last_res)}
        };
        std::cout << out.dump(2) << "\n";
        return 0;
    }

    if (factory_path.empty()) {
        std::cerr << "Usage: forge_ecs_cli [--catalog | --bench-gate2a | --factory <fg.json> --demands <d.json> [--pack] [--portfolio] [--optimize] [--export-usd <out.usda>]]\n";
        return 1;
    }

    std::ifstream ifs(factory_path);
    if (!ifs) {
        std::cerr << "Failed to open factory JSON: " << factory_path << "\n";
        return 1;
    }
    json fj;
    ifs >> fj;
    fir::FactoryGraph fg = fir::factory_graph_from_json(fj);
    if (do_pack) fg = forge_ecs::pack_factory_floor(fg, catalog);

    std::vector<forge_ecs::PartDemand> dems;
    if (!demands_path.empty()) {
        std::ifstream dfs(demands_path);
        if (!dfs) {
            std::cerr << "Failed to open demands JSON: " << demands_path << "\n";
            return 1;
        }
        json dj;
        dfs >> dj;
        dems = demands_from_json(dj);
    } else if (fj.contains("demands")) {
        dems = demands_from_json(fj["demands"]);
    }

    forge_ecs::SimConfig cfg;
    cfg.shifts_per_day = shifts;
    cfg.seed = seed;

    if (do_optimize) {
        auto opt = forge_ecs::optimize_factory_sa(fg, dems, catalog, cfg, {}, max_capex, sa_iters, seed);
        if (!usd_out.empty() && !opt.best_portfolio.scenarios.empty()) {
            forge_ecs::export_factory_to_usda(opt.best_factory, catalog, usd_out, &opt.best_portfolio.scenarios[0]);
        }
        auto sp = forge_ecs::verify_factory_spatial(opt.best_factory, catalog);
        json out = {
            {"opt_wall_ms", opt.opt_wall_ms},
            {"evaluations", opt.evaluations},
            {"spatial", spatial_to_json(sp)},
            {"portfolio", portfolio_to_json(opt.best_portfolio)},
            {"best_factory", fir::factory_graph_to_json(opt.best_factory)}
        };
        std::cout << out.dump(2) << "\n";
        return 0;
    }

    auto sp = forge_ecs::verify_factory_spatial(fg, catalog);
    if (do_portfolio) {
        auto port = forge_ecs::evaluate_factory_portfolio(fg, dems, catalog, cfg);
        if (!usd_out.empty() && !port.scenarios.empty()) {
            forge_ecs::export_factory_to_usda(fg, catalog, usd_out, &port.scenarios[0]);
        }
        json out = {
            {"spatial", spatial_to_json(sp)},
            {"portfolio", portfolio_to_json(port)}
        };
        std::cout << out.dump(2) << "\n";
        return 0;
    }

    auto sim = forge_ecs::simulate_factory(fg, dems, catalog, cfg);
    if (!usd_out.empty()) {
        forge_ecs::export_factory_to_usda(fg, catalog, usd_out, &sim);
    }
    json out = {
        {"spatial", spatial_to_json(sp)},
        {"simulation", sim_result_to_json(sim)}
    };
    std::cout << out.dump(2) << "\n";
    return 0;
}
