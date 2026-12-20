#include "assist_graph.hpp"
#include "custom_overlay.hpp"
#include "fir/json_io.hpp"
#include "skill_tree.hpp"
#include "step_checker.hpp"
#include "weld_bom_validator.hpp"
#include "y145_validator.hpp"

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRep_Builder.hxx>
#include <STEPControl_Writer.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Ax2.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>

#include <cstdio>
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

    std::cout << "[PASS] test_assist_and_skill_tree (ASSIST + SkillTree verified)\n";
}

void test_ap242_semantic_pmi_3way(const std::string& repo_root) {
    printguard::StepChecker sc;
    std::string ctc1 = repo_root + "/data/raw/nist-mbe-pmi/nist_pmi_step/NIST-PMI-STEP-Files/nist_ctc_01_asme1_ap242-e1.stp";
    auto g = sc.inspect_step(ctc1);
    REQUIRE(g.loaded);
    REQUIRE(g.pmi.schema_name == "AP242");
    REQUIRE(g.pmi.embedded_datum_labels.size() == 3);
    REQUIRE(g.pmi.semantic_gdt.size() >= 6);
    REQUIRE(g.pmi.xde_parsed);
    REQUIRE(g.pmi.xde_bound_gdt_count >= 6);
    REQUIRE(g.pmi.xde_bound_face_count >= 14);

    // Clean 3-way match against NIST CTC-01 AP242 PMI (Position 0.75 A B C is bound to 2 planar slot faces in XDE)
    auto p_ok = base_clean_part();
    p_ok.unit_system = fir::UnitSystem::MM;
    p_ok.defined_datums = {"A", "B", "C"};
    p_ok.gdt_frames = {
        {"F1", fir::GdtCharacteristic::Flatness, 0.2, fir::UnitSystem::MM, false, fir::MaterialCondition::RFS, {}, fir::FeatureType::Plane, "", false, 0.0, {}, "", 1.0, fir::SlotStatus::Verified, {}},
        {"F2", fir::GdtCharacteristic::Perpendicularity, 1.5, fir::UnitSystem::MM, false, fir::MaterialCondition::RFS, {{"A", fir::MaterialCondition::RFS}}, fir::FeatureType::Plane, "", false, 0.0, {}, "", 1.0, fir::SlotStatus::Verified, {}},
        {"F3", fir::GdtCharacteristic::Position, 0.75, fir::UnitSystem::MM, false, fir::MaterialCondition::RFS, {{"A", fir::MaterialCondition::RFS}, {"B", fir::MaterialCondition::RFS}, {"C", fir::MaterialCondition::RFS}}, fir::FeatureType::Plane, "", false, 0.0, {}, "", 1.0, fir::SlotStatus::Verified, {}},
    };
    auto d_ok = sc.verify_against_step(p_ok, g);
    REQUIRE(!has_rule(d_ok, "PMI_001"));
    REQUIRE(!has_rule(d_ok, "PMI_002"));
    REQUIRE(!has_rule(d_ok, "PMI_003"));
    REQUIRE(!has_rule(d_ok, "PMI_004"));

    // PMI_001: 2D print introduces phantom Datum D absent from 3D AP242 PMI
    auto p_d = p_ok;
    p_d.defined_datums.push_back("D");
    REQUIRE(has_rule(sc.verify_against_step(p_d, g), "PMI_001"));

    // PMI_002: 2D Flatness 0.50mm conflicts with 3D AP242 Flatness 0.20mm
    auto p_t = p_ok;
    p_t.gdt_frames[0].tolerance_val = 0.50;
    REQUIRE(has_rule(sc.verify_against_step(p_t, g), "PMI_002"));

    // PMI_003: 2D Cylindricity frame missing from 3D AP242 PMI
    auto p_c = p_ok;
    p_c.gdt_frames.push_back({"F4", fir::GdtCharacteristic::Cylindricity, 0.1, fir::UnitSystem::MM, false, fir::MaterialCondition::RFS, {}, fir::FeatureType::CylinderHole, "", false, 0.0, {}, "", 1.0, fir::SlotStatus::Verified, {}});
    REQUIRE(has_rule(sc.verify_against_step(p_c, g), "PMI_003"));

    // PMI_004: XDE TopoDS_Face surface-type contradiction (2D Flatness 0.2 claims CylinderHole, 3D XDE binds Plane)
    auto p_face_bad = p_ok;
    p_face_bad.gdt_frames[0].target_feature_type = fir::FeatureType::CylinderHole;
    REQUIRE(has_rule(sc.verify_against_step(p_face_bad, g), "PMI_004"));

    // PMI_004 on NIST CTC-02: Position 1.5 A B C binds 4 Cylinder faces in XDE (CylinderHole passes, Plane fails)
    std::string ctc2 = repo_root + "/data/raw/nist-mbe-pmi/nist_pmi_step/NIST-PMI-STEP-Files/nist_ctc_02_asme1_ap242-e2.stp";
    auto g2 = sc.inspect_step(ctc2);
    REQUIRE(g2.loaded && g2.pmi.xde_parsed && g2.pmi.xde_bound_gdt_count >= 20 && g2.pmi.xde_bound_face_count >= 30);
    auto p2_ok = base_clean_part();
    p2_ok.unit_system = fir::UnitSystem::MM;
    p2_ok.defined_datums = {"A", "B", "C"};
    p2_ok.gdt_frames = {
        {"F_POS", fir::GdtCharacteristic::Position, 1.5, fir::UnitSystem::MM, true, fir::MaterialCondition::RFS,
         {{"A", fir::MaterialCondition::RFS}, {"B", fir::MaterialCondition::RFS}, {"C", fir::MaterialCondition::RFS}},
         fir::FeatureType::CylinderHole, "", false, 0.0, {}, "", 1.0, fir::SlotStatus::Verified, {}}
    };
    REQUIRE(!has_rule(sc.verify_against_step(p2_ok, g2), "PMI_004"));
    auto p2_bad = p2_ok;
    p2_bad.gdt_frames[0].target_feature_type = fir::FeatureType::Plane;
    REQUIRE(has_rule(sc.verify_against_step(p2_bad, g2), "PMI_004"));

    std::cout << "[PASS] test_ap242_semantic_pmi_3way (NIST CTC-01/02 XDE face-bound PMI_001..PMI_004 verified)\n";
}

void test_weld_and_bom_validator() {
    printguard::WeldBomValidator wb;

    // Clean aluminum GTAW weld with AWS D17.1 & ER4043 filler + clean BOM
    auto p_ok = base_clean_part();
    p_ok.mil_specs.push_back({"W1", "AWS D17.1", "AWS D17.1", "Class A", "", "", 1.0, fir::SlotStatus::Verified, {}});
    p_ok.weld_callouts.push_back({"WC1", "Fillet", "GTAW", 3.0, true, false, "ER4043", "AWS D17.1", "3MM ALL AROUND GTAW", 1.0, fir::SlotStatus::Verified, {}});
    p_ok.bom_items.push_back({1, "TEST-001", "19200", "HOUSING", "6061-T6 ALUMINUM", 1, "", 1.0, fir::SlotStatus::Verified, {}});
    REQUIRE(wb.validate(p_ok).empty());

    // WELD_001: 7075-T6 hot-crack fusion weld trap
    auto p_7075 = p_ok;
    p_7075.material_alloy = "7075-T6";
    REQUIRE(has_rule(wb.validate(p_7075), "WELD_001"));

    // WELD_001: Stainless filler ER308L on 6061-T6 aluminum
    auto p_fill = p_ok;
    p_fill.weld_callouts[0].filler_alloy = "ER308L";
    REQUIRE(has_rule(wb.validate(p_fill), "WELD_001"));

    // WELD_002: Missing welding specification
    auto p_nospec = p_ok;
    p_nospec.mil_specs.clear();
    p_nospec.weld_callouts[0].governing_spec = "";
    REQUIRE(has_rule(wb.validate(p_nospec), "WELD_002"));

    // WELD_003: Non-positive weld size
    auto p_sz = p_ok;
    p_sz.weld_callouts[0].size_mm = 0.0;
    REQUIRE(has_rule(wb.validate(p_sz), "WELD_003"));

    // BOM_001: Duplicate find number
    auto p_dup = p_ok;
    p_dup.bom_items.push_back({1, "SUB-002", "19200", "BRACKET", "6061-T6", 2, "", 1.0, fir::SlotStatus::Verified, {}});
    REQUIRE(has_rule(wb.validate(p_dup), "BOM_001"));

    // BOM_002: BOM material contradicts title-block material
    auto p_mat = p_ok;
    p_mat.bom_items[0].material = "316L STAINLESS STEEL";
    REQUIRE(has_rule(wb.validate(p_mat), "BOM_002"));

    std::cout << "[PASS] test_weld_and_bom_validator (WELD_001..003 & BOM_001..002 verified)\n";
}

void test_b3_assembly_thread_nurbs(const std::string& repo_root) {
    printguard::StepChecker sc;

    // 1. Real public MBx-IF AP214 assembly (as1-oc-214.stp): 18 leaf solids, 5 unique parts, 0 interferences
    std::string as1_stp = repo_root + "/data/raw/nist-mbe-pmi/as1-oc-214/as1-oc-214.stp";
    auto g_asm = sc.inspect_step(as1_stp);
    REQUIRE(g_asm.loaded);
    REQUIRE(g_asm.assembly.is_assembly);
    REQUIRE(g_asm.assembly.root_product == "as1");
    REQUIRE(g_asm.assembly.total_leaf_instances == 18);
    REQUIRE(g_asm.assembly.leaf_components.size() == 5);
    REQUIRE(g_asm.assembly.interferences.empty());
    REQUIRE(g_asm.nurbs.nurbs_face_count > 0);
    REQUIRE(g_asm.nurbs.degenerate_nurbs_faces == 0);

    // Clean matching BOM -> 0 ASM violations
    fir::PartSpec p_clean_asm;
    p_clean_asm.part_id = "AS1-CLEAN";
    p_clean_asm.bom_items = {
        {1, "plate", "", "plate", "steel", 1, "", 1.0, fir::SlotStatus::Verified, {}},
        {2, "rod", "", "rod", "steel", 1, "", 1.0, fir::SlotStatus::Verified, {}},
        {3, "l-bracket", "", "l-bracket", "steel", 2, "", 1.0, fir::SlotStatus::Verified, {}},
        {4, "bolt", "", "bolt", "steel", 6, "", 1.0, fir::SlotStatus::Verified, {}},
        {5, "nut", "", "nut", "steel", 8, "", 1.0, fir::SlotStatus::Verified, {}},
    };
    auto d_asm_clean = sc.verify_against_step(p_clean_asm, g_asm);
    REQUIRE(!has_rule(d_asm_clean, "ASM_001"));
    REQUIRE(!has_rule(d_asm_clean, "ASM_002"));
    REQUIRE(!has_rule(d_asm_clean, "ASM_003"));

    // ASM_001 (missing BOM component + extra STEP component) & ASM_002 (wrong nut qty 4 vs 8)
    auto p_bad_asm = p_clean_asm;
    p_bad_asm.bom_items[4].quantity = 4; // should be 8
    p_bad_asm.bom_items.push_back({6, "phantom-washer", "", "phantom-washer", "steel", 2, "", 1.0, fir::SlotStatus::Verified, {}});
    auto d_asm_bad = sc.verify_against_step(p_bad_asm, g_asm);
    REQUIRE(has_rule(d_asm_bad, "ASM_001"));
    REQUIRE(has_rule(d_asm_bad, "ASM_002"));

    // 2. Synthesize a colliding 2-solid assembly via OCCT to prove ASM_003 exact intersection detection
    std::string collide_stp = "/tmp/printguard_test_collide.stp";
    {
        TopoDS_Shape b1 = BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0), 20.0, 20.0, 20.0).Shape();
        TopoDS_Shape b2 = BRepPrimAPI_MakeBox(gp_Pnt(10, 0, 0), 20.0, 20.0, 20.0).Shape(); // overlaps 10x20x20 = 4000 mm^3
        TopoDS_Compound comp;
        BRep_Builder builder;
        builder.MakeCompound(comp);
        builder.Add(comp, b1);
        builder.Add(comp, b2);
        STEPControl_Writer writer;
        writer.Transfer(comp, STEPControl_AsIs);
        writer.Write(collide_stp.c_str());
    }
    auto g_col = sc.inspect_step(collide_stp);
    std::remove(collide_stp.c_str());
    REQUIRE(g_col.loaded);
    REQUIRE(g_col.solid_count == 2);
    REQUIRE(!g_col.assembly.interferences.empty());
    REQUIRE(g_col.assembly.interferences[0].volume_mm3 > 3900.0);
    fir::PartSpec p_col;
    p_col.part_id = "COLLIDE-TEST";
    // Also test STEP_008 on flat-only box geometry: FreeformSurface GdtFrame must fail STEP_008
    p_col.gdt_frames.push_back({"F_NURBS", fir::GdtCharacteristic::ProfileOfSurface, 0.1, fir::UnitSystem::MM,
                                false, fir::MaterialCondition::RFS, {}, fir::FeatureType::FreeformSurface, "",
                                false, 0.0, {}, "", 1.0, fir::SlotStatus::Verified, {}});
    auto d_col = sc.verify_against_step(p_col, g_col);
    REQUIRE(has_rule(d_col, "ASM_003"));
    REQUIRE(has_rule(d_col, "STEP_008"));

    // 3. Synthesize a plate with a 5.0 mm (M6x1.0 tap drill) blind bore of depth 12.0 mm -> verify STEP_007
    std::string thread_stp = "/tmp/printguard_test_thread.stp";
    {
        TopoDS_Shape plate = BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0), 40.0, 40.0, 20.0).Shape();
        TopoDS_Shape drill = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(20, 20, 8), gp_Dir(0, 0, 1)), 2.5, 15.0).Shape(); // dia=5.0mm, depth in plate=12.0mm
        TopoDS_Shape cut = BRepAlgoAPI_Cut(plate, drill).Shape();
        STEPControl_Writer writer;
        writer.Transfer(cut, STEPControl_AsIs);
        writer.Write(thread_stp.c_str());
    }
    auto g_thr = sc.inspect_step(thread_stp);
    std::remove(thread_stp.c_str());
    REQUIRE(g_thr.loaded);

    fir::PartSpec p_thr_ok;
    p_thr_ok.part_id = "THREAD-OK";
    p_thr_ok.thread_callouts.push_back({"T1", "M6x1.0", true, 10.0, 1, "6H", "M6x1.0-6H DP 10", 1.0, fir::SlotStatus::Verified, {}});
    REQUIRE(!has_rule(sc.verify_against_step(p_thr_ok, g_thr), "STEP_007"));

    // Wrong thread size (M8x1.25 expects 6.75 mm tap drill, bore is 5.0 mm) -> STEP_007
    auto p_thr_wrong_dia = p_thr_ok;
    p_thr_wrong_dia.thread_callouts[0].designation = "M8x1.25";
    REQUIRE(has_rule(sc.verify_against_step(p_thr_wrong_dia, g_thr), "STEP_007"));

    // Excessive depth (requires 18.0 mm depth, bore is 12.0 mm) -> STEP_007
    auto p_thr_deep = p_thr_ok;
    p_thr_deep.thread_callouts[0].depth_mm = 18.0;
    REQUIRE(has_rule(sc.verify_against_step(p_thr_deep, g_thr), "STEP_007"));

    std::cout << "[PASS] test_b3_assembly_thread_nurbs (ASM_001..003, STEP_007, STEP_008 verified)\n";
}

void test_b4_custom_overlay_and_shop_rules(const std::string& repo_root) {
    std::string db = repo_root + "/data/locked/assist_specs.db";
    std::string overlay = repo_root + "/data/examples/aerospace_shop_overlay.json";
    std::string shop_rules = repo_root + "/data/examples/aerospace_shop_rules.json";

    // 1. Custom spec overlay precedence over base read-only ASSIST DB
    printguard::AssistGraph ag(db);
    REQUIRE(ag.is_open());
    printguard::AssistSpecRecord base_rec;
    REQUIRE(ag.lookup("MIL-A-8625F", base_rec));
    REQUIRE(base_rec.status == "SUPERSEDED"); // Base DB says SUPERSEDED

    REQUIRE(ag.load_custom_specs_json(overlay));
    REQUIRE(ag.custom_spec_count() >= 4);

    // Overlay extends catalog with custom prime spec EX-PRIME-ANODIZE-01
    printguard::AssistSpecRecord cust_rec;
    REQUIRE(ag.lookup("EX-PRIME-ANODIZE-01", cust_rec));
    REQUIRE(cust_rec.status == "ACTIVE");
    REQUIRE(cust_rec.nadcap_required);
    REQUIRE(cust_rec.provenance.find("aerospace_shop_overlay.json") != std::string::npos);

    // Overlay overrides base MIL-A-8625F to ACTIVE waiver without editing assist_specs.db
    printguard::AssistSpecRecord waived_rec;
    REQUIRE(ag.lookup("MIL-A-8625F", waived_rec));
    REQUIRE(waived_rec.status == "ACTIVE");
    REQUIRE(waived_rec.provenance.find("aerospace_shop_overlay.json") != std::string::npos);

    // Custom superseded prime spec triggers SPEC_001 with overlay provenance
    fir::PartSpec p_spec;
    p_spec.part_id = "OVERLAY-TEST";
    p_spec.material_alloy = "316L";
    p_spec.material_family = "stainless";
    p_spec.mil_specs.push_back({"S1", "EX-PRIME-PASSIVATE-OLD", "EX-PRIME-PASSIVATE-OLD", "", "", "", 1.0, fir::SlotStatus::Verified, {}});
    auto d_spec = ag.verify_specs(p_spec);
    REQUIRE(has_rule(d_spec, "SPEC_001"));
    REQUIRE(d_spec[0].evidence.find("aerospace_shop_overlay.json") != std::string::npos);

    // 2. Shop capability & customer quality gate rules (SHOP_001..SHOP_004)
    printguard::ShopRuleEngine se;
    REQUIRE(se.load_json(shop_rules));

    // Clean compliant part -> 0 shop violations
    fir::PartSpec p_shop_ok;
    p_shop_ok.part_id = "SHOP-OK";
    p_shop_ok.material_alloy = "6061-T6";
    p_shop_ok.material_family = "aluminum";
    p_shop_ok.bbox_mm = {200.0, 150.0, 80.0, 2400000.0, 100000.0, true};
    p_shop_ok.dimensions.push_back({"R1", fir::DimensionType::Radius, 3.0, 0.1, 0.1, fir::UnitSystem::MM, 1, false, false, fir::FeatureType::Edge, "", 1.0, fir::SlotStatus::Verified, {}});
    REQUIRE(se.evaluate(p_shop_ok).empty());

    // SHOP_001 (envelope 650mm > 500mm), SHOP_002 (fillet 0.5mm < 1.5mm), SHOP_003 (magnesium prohibited), SHOP_004 (tight tol missing AS9102)
    fir::PartSpec p_shop_bad = p_shop_ok;
    p_shop_bad.bbox_mm = {650.0, 150.0, 80.0, 0.0, 0.0, true};
    p_shop_bad.dimensions[0].nominal = 0.5;
    p_shop_bad.dimensions[0].tol_plus = 0.01;
    p_shop_bad.dimensions[0].tol_minus = 0.01;
    p_shop_bad.material_alloy = "AZ31B";
    p_shop_bad.material_family = "magnesium";
    auto d_shop_bad = se.evaluate(p_shop_bad);
    REQUIRE(has_rule(d_shop_bad, "SHOP_001"));
    REQUIRE(has_rule(d_shop_bad, "SHOP_002"));
    REQUIRE(has_rule(d_shop_bad, "SHOP_003"));
    REQUIRE(has_rule(d_shop_bad, "SHOP_004"));

    std::cout << "[PASS] test_b4_custom_overlay_and_shop_rules (overlay precedence & SHOP_001..004 verified)\n";
}

} // namespace

int main(int argc, char** argv) {
    std::string repo_root = (argc > 1) ? argv[1] : ".";
    test_y145_and_z3_smt();
    test_occt_step_full_metrology(repo_root);
    test_assist_and_skill_tree(repo_root);
    test_ap242_semantic_pmi_3way(repo_root);
    test_weld_and_bom_validator();
    test_b3_assembly_thread_nurbs(repo_root);
    test_b4_custom_overlay_and_shop_rules(repo_root);
    std::cout << "ALL C++20 PRINTGUARD UNIT TESTS PASSED (RELEASE-SAFE REQUIRE).\n";
    return 0;
}
