#include "assist_graph.hpp"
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
    std::string skill_rules_path;
    std::string inspect_step_only;
    std::string out_json_path;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--part-json" && i + 1 < argc) part_json_path = argv[++i];
        else if (arg == "--step" && i + 1 < argc) step_path = argv[++i];
        else if (arg == "--assist-db" && i + 1 < argc) assist_db_path = argv[++i];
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
        nlohmann::json pdists = nlohmann::json::array();
        for (const auto& pd : g.planar_distances) {
            pdists.push_back(pd.distance_mm);
        }
        nlohmann::json sem_gdt = nlohmann::json::array();
        for (const auto& sg : g.pmi.semantic_gdt) {
            sem_gdt.push_back({
                {"name", sg.name},
                {"characteristic", fir::to_string(sg.characteristic)},
                {"tolerance_mm", sg.tolerance_mm},
                {"material_condition", fir::to_string(sg.material_condition)},
                {"datums", sg.datums}
            });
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
                {"geometric_tolerance_entities", g.pmi.geometric_tolerance_entities},
                {"datum_feature_entities", g.pmi.datum_feature_entities},
                {"dimensional_size_entities", g.pmi.dimensional_size_entities},
                {"embedded_datum_labels", g.pmi.embedded_datum_labels},
                {"semantic_gdt", sem_gdt}
            }},
            {"fillet_radii_mm", g.fillet_radii_mm},
            {"planar_distance_count", g.planar_distances.size()},
            {"cylinders", cyls}
        };
        std::cout << out.dump(2) << "\n";
        return g.loaded ? 0 : 1;
    }

    if (part_json_path.empty()) {
        std::cerr << "Usage: printguard_cli --part-json <file> [--step <file>] [--assist-db <db>] [--skill-rules <json>] [--out <file>]\n"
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

    // 1. Formal ASME Y14.5 Validator
    printguard::Y145Validator y145;
    auto y_diags = y145.validate(part);

    // 2. Native OCCT STEP Cross-Verification
    printguard::StepGeometrySummary geom;
    std::vector<fir::VerifyDiagnostic> s_diags;
    if (!step_path.empty()) {
        geom = step_checker.inspect_step(step_path);
        s_diags = step_checker.verify_against_step(part, geom);
    }

    // 3. Offline DLA ASSIST MIL-SPEC/AMS Verification & ProcessDAG Compilation
    std::vector<fir::VerifyDiagnostic> a_diags;
    if (!assist_db_path.empty()) {
        printguard::AssistGraph assist(assist_db_path);
        a_diags = assist.verify_specs(part);
        report.process_dag = assist.compile_process_dag(part, step_path.empty() ? nullptr : &geom);
    }

    // 4. Inherited Family-Level Skill Tree
    printguard::VerificationSkillTree tree;
    if (!skill_rules_path.empty()) {
        tree.load_promoted_rules_json(skill_rules_path);
    }
    auto k_diags = tree.evaluate(part, report.process_dag);

    // 5. AWS A2.4 Weld-Symbol & Parts-List / BOM Verification
    printguard::WeldBomValidator wb_val;
    auto wb_diags = wb_val.validate(part);

    auto append = [&](const std::vector<fir::VerifyDiagnostic>& src) {
        for (const auto& d : src) {
            if (d.category == "y145") report.y145_violations++;
            else if (d.category == "step_drift") report.step_drifts++;
            else if (d.category == "pmi_drift") report.pmi_drifts++;
            else if (d.category == "assist_spec") report.spec_violations++;
            else if (d.category == "weld") report.weld_violations++;
            else if (d.category == "bom") report.bom_violations++;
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
