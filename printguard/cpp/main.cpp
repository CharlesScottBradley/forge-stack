#include "assist_graph.hpp"
#include "custom_overlay.hpp"
#include "fir/json_io.hpp"
#include "skill_tree.hpp"
#include "step_checker.hpp"
#include "weld_bom_validator.hpp"
#include "y145_validator.hpp"

#include <chrono>
#include <fstream>
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    std::string part_json_path;
    std::string step_path;
    std::string assist_db_path;
    std::string custom_specs_path;
    std::string shop_rules_path;
    std::string skill_rules_path;
    std::string inspect_step_only;
    std::string out_json_path;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--part-json" && i + 1 < argc) part_json_path = argv[++i];
        else if (arg == "--step" && i + 1 < argc) step_path = argv[++i];
        else if (arg == "--assist-db" && i + 1 < argc) assist_db_path = argv[++i];
        else if (arg == "--custom-specs" && i + 1 < argc) custom_specs_path = argv[++i];
        else if (arg == "--shop-rules" && i + 1 < argc) shop_rules_path = argv[++i];
        else if (arg == "--skill-rules" && i + 1 < argc) skill_rules_path = argv[++i];
        else if (arg == "--inspect-step" && i + 1 < argc) inspect_step_only = argv[++i];
        else if (arg == "--out" && i + 1 < argc) out_json_path = argv[++i];
    }

    printguard::StepChecker step_checker;

    if (!inspect_step_only.empty()) {
        auto g = step_checker.inspect_step(inspect_step_only);
        nlohmann::json cyls = nlohmann::json::array();
        for (const auto& c : g.cylinders) {
            cyls.push_back({
                {"diameter_mm", c.diameter_mm},
                {"depth_mm", c.depth_mm},
                {"is_hole", c.is_hole},
                {"face_count", c.face_count},
                {"axis", {c.axis_x, c.axis_y, c.axis_z}},
                {"origin", {c.origin_x, c.origin_y, c.origin_z}}
            });
        }
        nlohmann::json sem_gdt = nlohmann::json::array();
        for (const auto& sg : g.pmi.semantic_gdt) {
            sem_gdt.push_back({
                {"name", sg.name},
                {"characteristic", fir::to_string(sg.characteristic)},
                {"tolerance_mm", sg.tolerance_mm},
                {"material_condition", fir::to_string(sg.material_condition)},
                {"datums", sg.datums},
                {"bound_face_count", sg.bound_face_count},
                {"bound_face_types", sg.bound_face_types}
            });
        }
        nlohmann::json asm_comps = nlohmann::json::array();
        for (const auto& ac : g.assembly.leaf_components) {
            asm_comps.push_back({{"name", ac.name}, {"occurrence_count", ac.occurrence_count}});
        }
        nlohmann::json asm_infs = nlohmann::json::array();
        for (const auto& inf : g.assembly.interferences) {
            asm_infs.push_back({{"solid_a", inf.solid_a}, {"solid_b", inf.solid_b}, {"volume_mm3", inf.volume_mm3}});
        }
        nlohmann::json out = {
            {"loaded", g.loaded},
            {"step_path", g.step_path},
            {"error", g.error},
            {"parse_ms", g.parse_ms},
            {"solid_count", g.solid_count},
            {"face_count", g.face_count},
            {"planar_face_count", g.planar_face_count},
            {"bbox_mm", {
                {"dx_mm", g.bbox_mm.dx_mm},
                {"dy_mm", g.bbox_mm.dy_mm},
                {"dz_mm", g.bbox_mm.dz_mm},
                {"volume_mm3", g.bbox_mm.volume_mm3},
                {"surface_area_mm2", g.bbox_mm.surface_area_mm2},
                {"valid", g.bbox_mm.valid}
            }},
            {"pmi", {
                {"schema_name", g.pmi.schema_name},
                {"unit_is_inch", g.pmi.unit_is_inch},
                {"xde_parsed", g.pmi.xde_parsed},
                {"xde_bound_gdt_count", g.pmi.xde_bound_gdt_count},
                {"xde_bound_face_count", g.pmi.xde_bound_face_count},
                {"geometric_tolerance_entities", g.pmi.geometric_tolerance_entities},
                {"datum_feature_entities", g.pmi.datum_feature_entities},
                {"dimensional_size_entities", g.pmi.dimensional_size_entities},
                {"embedded_datum_labels", g.pmi.embedded_datum_labels},
                {"semantic_gdt", sem_gdt}
            }},
            {"assembly", {
                {"is_assembly", g.assembly.is_assembly},
                {"root_product", g.assembly.root_product},
                {"nauo_edges", g.assembly.nauo_edges},
                {"total_leaf_instances", g.assembly.total_leaf_instances},
                {"leaf_components", asm_comps},
                {"interferences", asm_infs}
            }},
            {"nurbs", {
                {"nurbs_face_count", g.nurbs.nurbs_face_count},
                {"freeform_analytic_face_count", g.nurbs.freeform_analytic_face_count},
                {"degenerate_nurbs_faces", g.nurbs.degenerate_nurbs_faces},
                {"freeform_surface_area_mm2", g.nurbs.freeform_surface_area_mm2}
            }},
            {"fillet_radii_mm", g.fillet_radii_mm},
            {"planar_distance_count", g.planar_distances.size()},
            {"cylinders", cyls}
        };
        std::cout << out.dump(2) << "\n";
        return g.loaded ? 0 : 1;
    }

    if (part_json_path.empty()) {
        std::cerr << "Usage: printguard_cli --part-json <file> [--step <file>] [--assist-db <db>]\n"
                  << "                      [--custom-specs <json>] [--shop-rules <json>] [--skill-rules <json>] [--out <file>]\n"
                  << "   or: printguard_cli --inspect-step <file>\n";
        return 2;
    }

    auto t0 = std::chrono::steady_clock::now();

    std::ifstream ifs(part_json_path);
    if (!ifs.is_open()) {
        std::cerr << "Failed to open part JSON: " << part_json_path << "\n";
        return 1;
    }
    nlohmann::json pj;
    ifs >> pj;
    fir::PartSpec part = fir::part_spec_from_json(pj);

    fir::VerifyReport report;
    report.part_id = part.part_id;

    // 1. Formal ASME Y14.5 Validator + Z3 SMT
    printguard::Y145Validator y145;
    auto y_diags = y145.validate(part);

    // 2. Native OCCT STEP B-Rep, AP242 PMI, Assembly NAUO, Thread & NURBS Cross-Verification
    printguard::StepGeometrySummary geom;
    std::vector<fir::VerifyDiagnostic> s_diags;
    if (!step_path.empty()) {
        geom = step_checker.inspect_step(step_path);
        s_diags = step_checker.verify_against_step(part, geom);
    }

    // 3. Offline DLA ASSIST + Custom Shop/Prime Spec Overlay Verification & ProcessDAG Compilation
    std::vector<fir::VerifyDiagnostic> a_diags;
    if (!assist_db_path.empty() || !custom_specs_path.empty()) {
        printguard::AssistGraph assist(assist_db_path);
        if (!custom_specs_path.empty()) {
            assist.load_custom_specs_json(custom_specs_path);
        }
        a_diags = assist.verify_specs(part);
        report.process_dag = assist.compile_process_dag(part, step_path.empty() ? nullptr : &geom);
    }

    // 4. Shop-Floor & Prime-Contractor Capability/Quality Rules (SHOP_001..004)
    std::vector<fir::VerifyDiagnostic> shop_diags;
    if (!shop_rules_path.empty()) {
        printguard::ShopRuleEngine shop_engine;
        if (shop_engine.load_json(shop_rules_path)) {
            shop_diags = shop_engine.evaluate(part, step_path.empty() ? nullptr : &geom);
        }
    }

    // 5. Inherited Family-Level Skill Tree
    printguard::VerificationSkillTree tree;
    if (!skill_rules_path.empty()) {
        tree.load_promoted_rules_json(skill_rules_path);
    }
    auto k_diags = tree.evaluate(part, report.process_dag);

    // 6. AWS A2.4 Weld-Symbol & Parts-List / BOM Verification
    printguard::WeldBomValidator wb_val;
    auto wb_diags = wb_val.validate(part);

    auto append = [&](const std::vector<fir::VerifyDiagnostic>& src) {
        for (const auto& d : src) {
            if (d.category == "y145") report.y145_violations++;
            else if (d.category == "step_drift") report.step_drifts++;
            else if (d.category == "pmi_drift") report.pmi_drifts++;
            else if (d.category == "assembly") report.assembly_violations++;
            else if (d.category == "thread") report.thread_violations++;
            else if (d.category == "nurbs") report.nurbs_violations++;
            else if (d.category == "assist_spec") report.spec_violations++;
            else if (d.category == "weld") report.weld_violations++;
            else if (d.category == "bom") report.bom_violations++;
            else if (d.category == "shop_rule") report.shop_violations++;
            else if (d.category == "abstention") report.abstained_slots++;
            else if (d.category == "skill_tree" && (d.severity == fir::Severity::Error || d.severity == fir::Severity::Critical)) {
                report.skill_tree_violations++;
            }
            if (d.severity == fir::Severity::Error || d.severity == fir::Severity::Critical) {
                report.passed = false;
            }
            report.diagnostics.push_back(d);
        }
    };
    append(y_diags);
    append(s_diags);
    append(a_diags);
    append(shop_diags);
    append(k_diags);
    append(wb_diags);

    auto t1 = std::chrono::steady_clock::now();
    report.verify_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    std::string serialized = fir::verify_report_to_json(report).dump(2);
    if (!out_json_path.empty()) {
        std::ofstream ofs(out_json_path);
        ofs << serialized << "\n";
    } else {
        std::cout << serialized << "\n";
    }
    return 0;
}
