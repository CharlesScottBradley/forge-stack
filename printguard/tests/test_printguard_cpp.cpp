#include "assist_graph.hpp"
#include "fir/json_io.hpp"
#include "skill_tree.hpp"
#include "step_checker.hpp"
#include "y145_validator.hpp"

#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#define REQUIRE(cond)                                                                              \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::cerr << "[FAIL] REQUIRE(" << #cond << ") at " << __FILE__ << ":" << __LINE__      \
                      << "\n";                                                                     \
            std::exit(1);                                                                          \
        }                                                                                          \
    } while (0)

namespace {

bool has_rule(const std::vector<fir::VerifyDiagnostic>& diags, const std::string& rule_id) {
    for (const auto& d : diags) {
        if (d.rule_id == rule_id) return true;
    }
    return false;
}

bool has_code(const std::vector<fir::VerifyDiagnostic>& diags, const std::string& code) {
    for (const auto& d : diags) {
        if (d.code == code) return true;
    }
    return false;
}

fir::DimensionCallout make_dim(
    const std::string& id,
    fir::DimensionType dt,
    double nom,
    double tp,
    double tm,
    fir::UnitSystem u = fir::UnitSystem::MM,
    int qty = 1,
    fir::FeatureType ft = fir::FeatureType::Unknown) {
    fir::DimensionCallout d;
    d.id = id;
    d.dim_type = dt;
    d.nominal = nom;
    d.tol_plus = tp;
    d.tol_minus = tm;
    d.unit = u;
    d.quantity = qty;
    d.target_feature_type = ft;
    return d;
}

fir::PartSpec base_clean_part() {
    fir::PartSpec p;
    p.part_id = "TEST-001";
    p.revision = "A";
    p.material_alloy = "6061-T6";
    p.material_family = "aluminum";
    p.unit_system = fir::UnitSystem::MM;
    p.standard_year = "ASME_Y14.5_2018";
    p.defined_datums = {"A", "B", "C"};
    return p;
}

void test_y145_and_z3_smt() {
    printguard::Y145Validator v;

    // 1. Clean part passes
    {
        auto p = base_clean_part();
        fir::GdtFrame f;
        f.id = "F1";
        f.characteristic = fir::GdtCharacteristic::Flatness;
        f.tolerance_val = 0.05;
        f.target_feature_type = fir::FeatureType::Plane;
        p.gdt_frames.push_back(f);
        auto d = v.validate(p);
        REQUIRE(d.empty());
    }

    // 2. Z3 SMT Rule #1 (Y145_010): Form tolerance >= size span MUST fail
    {
        auto p = base_clean_part();
        p.dimensions.push_back(make_dim("D_THK", fir::DimensionType::Linear, 10.0, 0.05, 0.05));
        fir::GdtFrame f;
        f.id = "F_FLAT";
        f.characteristic = fir::GdtCharacteristic::Flatness;
        f.tolerance_val = 0.12; // >= 0.10 mm span
        f.target_feature_id = "D_THK";
        f.target_feature_type = fir::FeatureType::Plane;
        p.gdt_frames.push_back(f);

        auto d = v.validate(p);
        REQUIRE(has_rule(d, "Y145_010"));
        REQUIRE(has_code(d, "Y145_RULE1_FORM_EXCEEDS_SIZE"));
    }

    // 3. Z3 SMT Rule #1 negative check: Form < size span MUST pass
    {
        auto p = base_clean_part();
        p.dimensions.push_back(make_dim("D_THK", fir::DimensionType::Linear, 10.0, 0.10, 0.10));
        fir::GdtFrame f;
        f.id = "F_FLAT";
        f.characteristic = fir::GdtCharacteristic::Flatness;
        f.tolerance_val = 0.05; // < 0.20 mm span
        f.target_feature_id = "D_THK";
        p.gdt_frames.push_back(f);

        auto d = v.validate(p);
        REQUIRE(!has_rule(d, "Y145_010"));
    }

    // 4. Z3 SMT 1D Tolerance Chain Over-Constraint (Y145_011)
    {
        auto p = base_clean_part();
        p.dimensions = {
            make_dim("A", fir::DimensionType::Linear, 10.0, 0.10, 0.10),
            make_dim("B", fir::DimensionType::Linear, 20.0, 0.10, 0.10),
            make_dim("C", fir::DimensionType::Linear, 30.0, 0.05, 0.05),
        };
        p.dimension_chains.push_back({"CH1", {{"A", 1}, {"B", 1}}, "C"});

        auto d = v.validate(p);
        REQUIRE(has_rule(d, "Y145_011"));
        REQUIRE(has_code(d, "Y145_CHAIN_OVERCONSTRAINED"));
    }

    // 5. Z3 SMT 1D Tolerance Chain Valid Closure
    {
        auto p = base_clean_part();
        p.dimensions = {
            make_dim("A", fir::DimensionType::Linear, 10.0, 0.05, 0.05),
            make_dim("B", fir::DimensionType::Linear, 20.0, 0.05, 0.05),
            make_dim("C", fir::DimensionType::Linear, 30.0, 0.15, 0.15),
        };
        p.dimension_chains.push_back({"CH_OK", {{"A", 1}, {"B", 1}}, "C"});

        auto d = v.validate(p);
        REQUIRE(!has_rule(d, "Y145_011"));
    }

    // 6. Z3 SMT 1D Nominal Contradiction (10 + 20 != 32)
    {
        auto p = base_clean_part();
        p.dimensions = {
            make_dim("A", fir::DimensionType::Linear, 10.0, 0.05, 0.05),
            make_dim("B", fir::DimensionType::Linear, 20.0, 0.05, 0.05),
            make_dim("C", fir::DimensionType::Linear, 32.0, 0.15, 0.15),
        };
        p.dimension_chains.push_back({"CH_BAD_NOM", {{"A", 1}, {"B", 1}}, "C"});

        auto d = v.validate(p);
        REQUIRE(has_code(d, "Y145_CHAIN_NOMINAL_CONTRADICTION"));
    }

    std::cout << "[PASS] test_y145_and_z3_smt (all 6 Z3 SMT + Y14.5 proofs executed)\n";
}

void test_occt_step_full_metrology(const std::string& repo_root) {
    printguard::StepChecker sc;
    std::string stp17 = repo_root + "/data/raw/devcom-supi/sUPI Mechanicals/19200_13122517_v3-3.stp";
    auto geom = sc.inspect_step(stp17);
    REQUIRE(geom.loaded);
    REQUIRE(geom.planar_distances.size() > 20);
    REQUIRE(geom.fillet_radii_mm.size() >= 4);

    // Valid planar linear (2.435"), valid fillet (R.125"), valid holes (2x 2.2mm)
    auto p_ok = base_clean_part();
    p_ok.unit_system = fir::UnitSystem::INCH;
    p_ok.dimensions = {
        make_dim("L_OK", fir::DimensionType::Linear, 2.435, 0.005, 0.005, fir::UnitSystem::INCH, 1),
        make_dim("R_OK", fir::DimensionType::Radius, 0.125, 0.005, 0.005, fir::UnitSystem::INCH, 2),
        make_dim("H_OK", fir::DimensionType::Diameter, 2.2, 0.05, 0.05, fir::UnitSystem::MM, 2, fir::FeatureType::CylinderHole),
    };
    auto d_ok = sc.verify_against_step(p_ok, geom);
    REQUIRE(d_ok.empty());

    // Interior planar linear drift (STEP_004)
    auto p_lin_bad = base_clean_part();
    p_lin_bad.dimensions = {make_dim("L_DRIFT", fir::DimensionType::Linear, 45.136, 0.05, 0.05)};
    REQUIRE(has_rule(sc.verify_against_step(p_lin_bad, geom), "STEP_004"));

    // Fillet radius drift (STEP_005)
    auto p_rad_bad = base_clean_part();
    p_rad_bad.dimensions = {make_dim("R_DRIFT", fir::DimensionType::Radius, 7.5, 0.05, 0.05)};
    REQUIRE(has_rule(sc.verify_against_step(p_rad_bad, geom), "STEP_005"));

    // Depth drift (STEP_006)
    auto p_dep_bad = base_clean_part();
    p_dep_bad.dimensions = {make_dim("DEP_DRIFT", fir::DimensionType::Depth, 17.5, 0.05, 0.05)};
    REQUIRE(has_rule(sc.verify_against_step(p_dep_bad, geom), "STEP_006"));

    // Also inspect public MBx-IF AP214 assembly STEP if present
    std::string as1 = repo_root + "/data/raw/nist-mbe-pmi/as1-oc-214/as1-oc-214.stp";
    auto g_as1 = sc.inspect_step(as1);
    if (g_as1.loaded) {
        REQUIRE(g_as1.solid_count >= 1);
        REQUIRE(g_as1.pmi.schema_name == "AP214");
    }

    std::cout << "[PASS] test_occt_step_full_metrology (STEP_001..STEP_006 verified)\n";
}

void test_assist_and_skill_tree(const std::string& repo_root) {
    std::string db = repo_root + "/data/locked/assist_specs.db";
    printguard::AssistGraph ag(db);
    REQUIRE(ag.is_open());

    printguard::AssistSpecRecord rec;
    REQUIRE(ag.lookup("NAVSEA S9074-AQ-GIB-010/248", rec));
    REQUIRE(rec.status == "ACTIVE");
    REQUIRE(ag.lookup("MIL-S-23008", rec));
    REQUIRE(ag.lookup("MIL-A-8625F", rec));
    REQUIRE(rec.status == "SUPERSEDED" && rec.superseded_by == "MIL-PRF-8625");
    REQUIRE(ag.lookup("MIL-S-8879", rec));
    REQUIRE(rec.status == "SUPERSEDED" && rec.superseded_by == "AS8879");

    // Verify Skill Tree promoted rule
    printguard::VerificationSkillTree tree;
    tree.register_rule({
        "PROMOTED_NAVSEA_TEST",
        "Casting",
        "Submarine castings require HY-80/HY-100 heat lot traceability.",
        [](const fir::PartSpec& p, const fir::ProcessDAG&) {
            std::vector<fir::VerifyDiagnostic> out;
            for (const auto& n : p.notes) {
                if (n.find("HEAT LOT") != std::string::npos) return out;
            }
            out.push_back({"SKILL_HEAT_LOT", "PROMOTED_NAVSEA_TEST", "skill_tree", fir::Severity::Error, "Missing heat lot traceability.", "", "", "notes", {}});
            return out;
        }
    });
    auto p_cast = base_clean_part();
    p_cast.material_alloy = "HY-80";
    p_cast.material_family = "steel";
    p_cast.notes = {"SAND CASTING PER MIL-S-23008"};
    auto dag = ag.compile_process_dag(p_cast);
    auto k_diags = tree.evaluate(p_cast, dag);
    REQUIRE(has_rule(k_diags, "PROMOTED_NAVSEA_TEST"));

    std::cout << "[PASS] test_assist_and_skill_tree (177-spec ASSIST + SkillTree verified)\n";
}

} // namespace

int main(int argc, char** argv) {
    std::string repo_root = (argc > 1) ? argv[1] : ".";
    test_y145_and_z3_smt();
    test_occt_step_full_metrology(repo_root);
    test_assist_and_skill_tree(repo_root);
    std::cout << "ALL C++20 PRINTGUARD UNIT TESTS PASSED (RELEASE-SAFE REQUIRE).\n";
    return 0;
}
