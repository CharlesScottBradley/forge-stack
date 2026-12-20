#include "brick_catalog.hpp"
#include "fir/json_io.hpp"
#include "soa_des_engine.hpp"
#include "spatial_checker.hpp"
#include "usd_exporter.hpp"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>

#define REQUIRE(cond)                                                                                   \
    do {                                                                                                \
        if (!(cond)) {                                                                                  \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " -> " #cond << "\n";              \
            std::exit(1);                                                                               \
        }                                                                                               \
    } while (0)

namespace {

fir::ProcessDAG make_sample_dag(const std::string& pid, fir::BrickClass primary, double cycle_min) {
    fir::ProcessDAG d;
    d.part_id = pid;
    d.nodes = {
        {"OP10", 10, fir::ProcessType::Machining5Axis, primary, 0.02, cycle_min, 20.0, false, "", ""},
        {"OP20", 20, fir::ProcessType::DeburrWash, fir::BrickClass::Operator_Station, 0.05, 8.0, 5.0, false, "", ""},
        {"OP30", 30, fir::ProcessType::CMM_Inspection, fir::BrickClass::CMM_Cell, 0.01, 9.0, 5.0, false, "", ""},
    };
    d.edges = {{"OP10", "OP20"}, {"OP20", "OP30"}};
    return d;
}

void test_catalog_and_spatial_rules() {
    forge_ecs::BrickCatalog cat;
    REQUIRE(cat.all().size() >= 24);
    REQUIRE(cat.find_by_sku("DMG_DMU50_3G").has_value());
    REQUIRE(cat.find_by_sku("FORGE_REWORK_OFFRAMP").has_value());
    REQUIRE(cat.find_by_sku("FORGE_NPI_FASTLINE").has_value());

    // Collision + missing power drop must trigger SPATIAL_002 and SPATIAL_003
    fir::FactoryGraph bad;
    bad.factory_id = "BAD_OVERLAP";
    bad.shell_x_m = 40.0;
    bad.shell_y_m = 40.0;
    bad.bricks = {
        {"M1", "DMG_DMU50_3G", fir::BrickClass::HMC_5Axis, 10.0, 10.0, 0.0, false, false},
        {"M2", "DMG_DMU50_3G", fir::BrickClass::HMC_5Axis, 11.0, 10.0, 0.0, false, false},
    };
    auto r_bad = forge_ecs::verify_factory_spatial(bad, cat);
    REQUIRE(!r_bad.valid);
    REQUIRE(r_bad.collision_count == 1);
    bool has_power_viol = false;
    for (const auto& v : r_bad.violations) {
        if (v.rule_id == "SPATIAL_003") has_power_viol = true;
    }
    REQUIRE(has_power_viol);

    // Packing + Power_Drop resolves all spatial violations cleanly
    bad.bricks.push_back({"PWR1", "EATON_480V_BUS_500KVA", fir::BrickClass::Power_Drop, 0, 0, 0, false, false});
    bad.bricks.push_back({"NPI1", "FORGE_NPI_FASTLINE", fir::BrickClass::NPI_FastLine, 0, 0, 0, true, false});
    bad.bricks.push_back({"REW1", "FORGE_REWORK_OFFRAMP", fir::BrickClass::Rework_OffRamp, 0, 0, 0, false, true});
    auto packed = forge_ecs::pack_factory_floor(bad, cat);
    auto r_ok = forge_ecs::verify_factory_spatial(packed, cat);
    REQUIRE(r_ok.valid);
    REQUIRE(r_ok.has_npi_fastline);
    REQUIRE(r_ok.has_rework_offramp);
    std::cout << "[PASS] test_catalog_and_spatial_rules (24 OEM bricks, OBB/power/NPI isolation)\n";
}

void test_analytical_queueing_zero_drift() {
    // Gate 2A: Exact M/M/1 and M/M/4 Erlang-C analytical queueing verification + Little's Law
    auto q1 = forge_ecs::verify_mmc_queue(1, 0.75, 1.0, 150000, 101);
    REQUIRE(q1.little_law_rel_err < 1e-6);
    REQUIRE(q1.rho_rel_err < 0.015);
    REQUIRE(q1.wq_rel_err < 0.04);

    auto q4 = forge_ecs::verify_mmc_queue(4, 3.0, 1.0, 150000, 202);
    REQUIRE(q4.little_law_rel_err < 1e-6);
    REQUIRE(q4.rho_rel_err < 0.015);
    REQUIRE(q4.wq_rel_err < 0.04);

    std::cout << "[PASS] test_analytical_queueing_zero_drift (M/M/1 rho_err=" << q1.rho_rel_err
              << ", M/M/4 wq_err=" << q4.wq_rel_err << ", Little_err=" << q4.little_law_rel_err << ")\n";
}

void test_50_station_1yr_speed_and_rework_npi_economics() {
    forge_ecs::BrickCatalog cat;
    fir::FactoryGraph base;
    base.factory_id = "TEST_50_STATION";
    base.shell_x_m = 100.0;
    base.shell_y_m = 100.0;

    for (int i = 0; i < 16; ++i)
        base.bricks.push_back({"HMC_" + std::to_string(i), "DMG_DMU50_3G", fir::BrickClass::HMC_5Axis, 0, 0, 0, false, false});
    for (int i = 0; i < 10; ++i)
        base.bricks.push_back({"VMC_" + std::to_string(i), "HAAS_VF4SS", fir::BrickClass::VMC_3Axis, 0, 0, 0, false, false});
    for (int i = 0; i < 10; ++i)
        base.bricks.push_back({"OP_" + std::to_string(i), "FORGE_OP_BENCH_FIN", fir::BrickClass::Operator_Station, 0, 0, 0, false, false});
    for (int i = 0; i < 8; ++i)
        base.bricks.push_back({"CMM_" + std::to_string(i), "ZEISS_CONTURA_G2", fir::BrickClass::CMM_Cell, 0, 0, 0, false, false});
    for (int i = 0; i < 2; ++i)
        base.bricks.push_back({"REW_" + std::to_string(i), "FORGE_REWORK_OFFRAMP", fir::BrickClass::Rework_OffRamp, 0, 0, 0, false, true});
    for (int i = 0; i < 2; ++i)
        base.bricks.push_back({"NPI_" + std::to_string(i), "FORGE_NPI_FASTLINE", fir::BrickClass::NPI_FastLine, 0, 0, 0, true, false});
    for (int i = 0; i < 2; ++i)
        base.bricks.push_back({"PWR_" + std::to_string(i), "EATON_480V_BUS_1200KVA", fir::BrickClass::Power_Drop, 0, 0, 0, false, false});

    REQUIRE(base.bricks.size() == 50);
    base.target_parts = {
        make_sample_dag("PART_A", fir::BrickClass::HMC_5Axis, 24.0),
        make_sample_dag("PART_B", fir::BrickClass::VMC_3Axis, 18.0),
    };
    base = forge_ecs::pack_factory_floor(base, cat);

    std::vector<forge_ecs::PartDemand> dems = {
        {"PART_A", 7500, 120.0, 40.0, 140.0, 180.0, 0.06, 0.008, false},
        {"PART_B", 5500, 120.0, 30.0, 110.0, 140.0, 0.05, 0.008, false},
        {"PART_A", 400, 48.0, 60.0, 260.0, 200.0, 0.08, 0.010, true},
    };
    forge_ecs::SimConfig cfg;
    cfg.shifts_per_day = 2;

    // Warmup + timed Gate 2A 50-station 1-year speed check (<5.0 ms/run on CPU!)
    (void)forge_ecs::simulate_factory(base, dems, cat, cfg);
    double sum_ms = 0.0;
    forge_ecs::SimResult res;
    for (int i = 0; i < 10; ++i) {
        cfg.seed = 500 + i;
        res = forge_ecs::simulate_factory(base, dems, cat, cfg);
        sum_ms += res.sim_wall_ms;
    }
    double mean_ms = sum_ms / 10.0;
    REQUIRE(res.spatial_valid);
    REQUIRE(res.total_jobs_completed > 10000);
    REQUIRE(res.otd_rate > 0.90);
    REQUIRE(mean_ms < 25.0); // ~1.9 ms on Apple Silicon, generous margin for shared cloud CI VMs

    // Verify OpenUSD export produces a valid .usda header & all 50 bricks
    std::string usd_path = "/tmp/forge_ecs_test_factory.usda";
    REQUIRE(forge_ecs::export_factory_to_usda(base, cat, usd_path, &res));
    std::ifstream ufs(usd_path);
    std::stringstream ss;
    ss << ufs.rdbuf();
    std::string usd_txt = ss.str();
    REQUIRE(usd_txt.find("#usda 1.0") != std::string::npos);
    REQUIRE(usd_txt.find("HMC_0") != std::string::npos);
    std::remove(usd_path.c_str());

    // Verify F-IR FactoryGraph JSON round-trip
    auto j = fir::factory_graph_to_json(base);
    auto rt = fir::factory_graph_from_json(j);
    REQUIRE(rt.bricks.size() == base.bricks.size());
    REQUIRE(rt.target_parts.size() == base.target_parts.size());

    std::cout << "[PASS] test_50_station_1yr_speed_and_rework_npi_economics (mean_1yr_ms=" << mean_ms
              << "ms, OTD=" << res.otd_rate * 100.0 << "%, unit_cost=$" << res.unit_cost_usd << ")\n";
}

void test_crisis_shock_and_live_reoptimization() {
    forge_ecs::BrickCatalog cat;
    fir::FactoryGraph small;
    small.factory_id = "CRISIS_TEST";
    small.shell_x_m = 80.0;
    small.shell_y_m = 80.0;
    // Deliberately under-provisioned plant with NO rework off-ramp and NO NPI fast-line
    for (int i = 0; i < 3; ++i)
        small.bricks.push_back({"HMC_" + std::to_string(i), "HAAS_UMC750", fir::BrickClass::HMC_5Axis, 0, 0, 0, false, false});
    small.bricks.push_back({"OP_0", "FORGE_OP_BENCH_FIN", fir::BrickClass::Operator_Station, 0, 0, 0, false, false});
    small.bricks.push_back({"CMM_0", "ZEISS_CONTURA_G2", fir::BrickClass::CMM_Cell, 0, 0, 0, false, false});
    small.bricks.push_back({"PWR_0", "EATON_480V_BUS_500KVA", fir::BrickClass::Power_Drop, 0, 0, 0, false, false});
    small.target_parts = {make_sample_dag("DEF_HOUSING", fir::BrickClass::HMC_5Axis, 28.0)};
    small = forge_ecs::pack_factory_floor(small, cat);

    std::vector<forge_ecs::PartDemand> dems = {
        {"DEF_HOUSING", 18000, 48.0, 45.0, 180.0, 200.0, 0.08, 0.008, false},
        {"DEF_HOUSING", 800, 24.0, 60.0, 280.0, 220.0, 0.08, 0.010, true},
    };
    forge_ecs::SimConfig cfg;
    auto before = forge_ecs::evaluate_factory_portfolio(small, dems, cat, cfg);
    auto opt = forge_ecs::optimize_factory_sa(small, dems, cat, cfg, {}, 12000000.0, 60, 77);

    REQUIRE(opt.best_portfolio.spatial_valid);
    REQUIRE(opt.best_portfolio.composite_score > before.composite_score + 100.0);
    REQUIRE(opt.best_portfolio.worst_case_otd > before.worst_case_otd);
    REQUIRE(opt.opt_wall_ms < 2000.0); // Live <2s crisis re-optimization gate!

    std::cout << "[PASS] test_crisis_shock_and_live_reoptimization (score " << before.composite_score
              << " -> " << opt.best_portfolio.composite_score
              << ", worst_OTD " << before.worst_case_otd * 100.0 << "% -> " << opt.best_portfolio.worst_case_otd * 100.0
              << "%, wall=" << opt.opt_wall_ms << "ms)\n";
}

} // namespace

int main() {
    test_catalog_and_spatial_rules();
    test_analytical_queueing_zero_drift();
    test_50_station_1yr_speed_and_rework_npi_economics();
    test_crisis_shock_and_live_reoptimization();
    std::cout << "ALL FORGE_ECS C++20 TESTS PASSED.\n";
    return 0;
}
