#include "skill_tree.hpp"
#include "fir/json_io.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <set>

namespace printguard {

VerificationSkillTree::VerificationSkillTree() {
    // Root branch: universal manufacturing & defense print checks
    register_rule({
        "SKILL_ROOT_001",
        "Root",
        "Verify revision & material alloy are explicitly populated before factory release.",
        [](const fir::PartSpec& part, const fir::ProcessDAG&) {
            std::vector<fir::VerifyDiagnostic> out;
            if (part.material_alloy.empty() || part.material_family == "unknown") {
                out.push_back({
                    "SKILL_MISSING_MATERIAL",
                    "SKILL_ROOT_001",
                    "skill_tree",
                    fir::Severity::Warning,
                    "Part '" + part.part_id + "' lacks a verified material alloy/family; process & finish rules cannot fully close.",
                    "material_alloy='" + part.material_alloy + "', material_family='" + part.material_family + "'",
                    "Extract or confirm base alloy from title block/notes before releasing to production.",
                    "material_alloy",
                    {}
                });
            }
            return out;
        }
    });

    // Precision Machining family branch
    register_rule({
        "SKILL_CNC_001",
        "Machining",
        "Flag ultra-tight tolerances (<0.012 mm) requiring precision grinding/honing or temperature-controlled CMM.",
        [](const fir::PartSpec& part, const fir::ProcessDAG&) {
            std::vector<fir::VerifyDiagnostic> out;
            for (size_t i = 0; i < part.gdt_frames.size(); ++i) {
                const auto& f = part.gdt_frames[i];
                if (f.status == fir::SlotStatus::Abstained) continue;
                double tol_mm = fir::to_mm(f.tolerance_val, f.unit);
                if (tol_mm > 0.0 && tol_mm < 0.012) {
                    out.push_back({
                        "SKILL_ULTRA_TIGHT_TOL",
                        "SKILL_CNC_001",
                        "skill_tree",
                        fir::Severity::Info,
                        "GD&T frame '" + f.id + "' specifies " + std::to_string(tol_mm) +
                            " mm (<0.012 mm); requires finish grinding/jig-boring and climate-controlled CMM.",
                        f.source_text,
                        "Route op through precision finishing + CMM_Cell in ProcessDAG.",
                        "gdt_frames[" + std::to_string(i) + "]",
                        f.crop
                    });
                }
            }
            return out;
        }
    });

    // Polymer / Metal Additive family branch
    register_rule({
        "SKILL_AM_001",
        "Additive",
        "Flag tight GD&T (<0.15 mm) on as-built Additive parts lacking post-machining allowance.",
        [](const fir::PartSpec& part, const fir::ProcessDAG& dag) {
            std::vector<fir::VerifyDiagnostic> out;
            bool has_cnc = false;
            for (const auto& n : dag.nodes) {
                if (n.process_type == fir::ProcessType::Machining3Axis ||
                    n.process_type == fir::ProcessType::Machining5Axis) {
                    has_cnc = true;
                }
            }
            for (size_t i = 0; i < part.gdt_frames.size(); ++i) {
                const auto& f = part.gdt_frames[i];
                if (f.status == fir::SlotStatus::Abstained) continue;
                double tol_mm = fir::to_mm(f.tolerance_val, f.unit);
                if (tol_mm > 0.0 && tol_mm < 0.15 && !has_cnc) {
                    out.push_back({
                        "SKILL_AM_TIGHT_NO_POST_CNC",
                        "SKILL_AM_001",
                        "skill_tree",
                        fir::Severity::Warning,
                        "Additive part '" + part.part_id + "' calls out " + std::to_string(tol_mm) +
                            " mm tolerance on '" + f.id + "' (<0.15 mm typical as-printed capability) without post-machining M-state.",
                        f.source_text,
                        "Add finish CNC operation and M-state stock allowance to ProcessDAG, or relax tolerance.",
                        "gdt_frames[" + std::to_string(i) + "]",
                        f.crop
                    });
                }
            }
            return out;
        }
    });

    // Sand Casting family branch
    register_rule({
        "SKILL_CAST_001",
        "Casting",
        "Require NDT (radiography/CT/penetrant) gate and finish CNC M-state on structural defense castings.",
        [](const fir::PartSpec& part, const fir::ProcessDAG& dag) {
            std::vector<fir::VerifyDiagnostic> out;
            bool has_ndt = false;
            for (const auto& n : dag.nodes) {
                if (n.process_type == fir::ProcessType::NDT_CT ||
                    n.process_type == fir::ProcessType::NDT_Radiography ||
                    n.process_type == fir::ProcessType::NDT_Penetrant ||
                    n.process_type == fir::ProcessType::NDT_Ultrasonic) {
                    has_ndt = true;
                }
            }
            if (!has_ndt) {
                out.push_back({
                    "SKILL_CAST_MISSING_NDT",
                    "SKILL_CAST_001",
                    "skill_tree",
                    fir::Severity::Warning,
                    "Casting part '" + part.part_id + "' has no NDT inspection specification in ProcessDAG.",
                    "Casting process detected with zero NDT ops.",
                    "Confirm volumetric NDT (ASTM E1742 radiography / CT) or liquid penetrant (ASTM E1417) requirement.",
                    "mil_specs",
                    {}
                });
            }
            return out;
        }
    });
}

void VerificationSkillTree::register_rule(SkillRule rule) {
    rules_.push_back(std::move(rule));
}

void VerificationSkillTree::load_promoted_rules_json(const std::string& json_path) {
    std::ifstream ifs(json_path);
    if (!ifs.is_open()) return;
    nlohmann::json j;
    ifs >> j;
    if (!j.is_array()) return;
    for (const auto& item : j) {
        std::string rid = item.value("rule_id", "PROMOTED_RULE");
        std::string branch = item.value("family_branch", "Root");
        std::string desc = item.value("description", "");
        std::string required_note_substr = item.value("require_note_substring", "");
        if (!required_note_substr.empty()) {
            register_rule({
                rid,
                branch,
                desc,
                [rid, desc, required_note_substr](const fir::PartSpec& part, const fir::ProcessDAG&) {
                    std::vector<fir::VerifyDiagnostic> out;
                    bool found = false;
                    for (const auto& n : part.notes) {
                        if (n.find(required_note_substr) != std::string::npos) {
                            found = true;
                            break;
                        }
                    }
                    if (!found) {
                        out.push_back({
                            "SKILL_PROMOTED_CHECK",
                            rid,
                            "skill_tree",
                            fir::Severity::Warning,
                            desc.empty() ? ("Missing required inherited clause: '" + required_note_substr + "'") : desc,
                            "Required clause '" + required_note_substr + "' absent from notes.",
                            "Verify against family standard or waive explicitly.",
                            "notes",
                            {}
                        });
                    }
                    return out;
                }
            });
        }
    }
}

std::vector<std::string> VerificationSkillTree::active_branches_for(
    const fir::PartSpec& part, const fir::ProcessDAG& dag) const {
    std::set<std::string> branches{"Root"};
    for (const auto& n : dag.nodes) {
        switch (n.process_type) {
            case fir::ProcessType::Machining3Axis:
            case fir::ProcessType::Machining5Axis:
            case fir::ProcessType::TurnMill:
                branches.insert("Machining");
                break;
            case fir::ProcessType::MetalAM_LPBF:
            case fir::ProcessType::MetalAM_DED:
                branches.insert("Additive");
                break;
            case fir::ProcessType::SandCasting:
            case fir::ProcessType::InvestmentCasting:
                branches.insert("Casting");
                break;
            default:
                break;
        }
    }
    for (const auto& note : part.notes) {
        if (note.find("ADDITIVE MANUFACTURING") != std::string::npos ||
            note.find("POWDER BED FUSION") != std::string::npos) {
            branches.insert("Additive");
        }
        if (note.find("CASTING") != std::string::npos) {
            branches.insert("Casting");
        }
    }
    return {branches.begin(), branches.end()};
}

std::vector<fir::VerifyDiagnostic> VerificationSkillTree::evaluate(
    const fir::PartSpec& part, const fir::ProcessDAG& dag) const {
    auto active = active_branches_for(part, dag);
    std::set<std::string> active_set(active.begin(), active.end());
    std::vector<fir::VerifyDiagnostic> out;
    for (const auto& rule : rules_) {
        if (active_set.count(rule.family_branch)) {
            auto r = rule.check(part, dag);
            out.insert(out.end(), r.begin(), r.end());
        }
    }
    return out;
}

} // namespace printguard
