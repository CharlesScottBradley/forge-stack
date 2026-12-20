#include "assist_graph.hpp"
#include "fir/json_io.hpp"

#include <sqlite3.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <sstream>

namespace printguard {

namespace {

std::string to_upper(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

std::string to_lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool material_allowed(const std::string& allowed_csv, const std::string& family) {
    if (allowed_csv.empty() || allowed_csv == "all" || family.empty() || family == "unknown") return true;
    std::string fam = to_lower(family);
    std::stringstream ss(to_lower(allowed_csv));
    std::string item;
    while (std::getline(ss, item, ',')) {
        item.erase(std::remove_if(item.begin(), item.end(), ::isspace), item.end());
        if (item == fam || item == "all") return true;
    }
    return false;
}

fir::ProcessType process_from_str(const std::string& s) {
    if (s == "Anodize") return fir::ProcessType::Anodize;
    if (s == "Passivation") return fir::ProcessType::Passivation;
    if (s == "ChromateConversion") return fir::ProcessType::ChromateConversion;
    if (s == "HeatTreat") return fir::ProcessType::HeatTreat;
    if (s == "Welding") return fir::ProcessType::Welding;
    if (s == "ShotPeen") return fir::ProcessType::ShotPeen;
    if (s == "Plating") return fir::ProcessType::Plating;
    if (s == "NDT_Penetrant") return fir::ProcessType::NDT_Penetrant;
    if (s == "NDT_Radiography") return fir::ProcessType::NDT_Radiography;
    if (s == "NDT_CT") return fir::ProcessType::NDT_CT;
    if (s == "NDT_Ultrasonic") return fir::ProcessType::NDT_Ultrasonic;
    if (s == "MetalAM_LPBF") return fir::ProcessType::MetalAM_LPBF;
    if (s == "MetalAM_DED") return fir::ProcessType::MetalAM_DED;
    if (s == "SandCasting") return fir::ProcessType::SandCasting;
    return fir::ProcessType::DeburrWash;
}

} // namespace

AssistGraph::AssistGraph(const std::string& sqlite_db_path) {
    sqlite3* raw = nullptr;
    if (sqlite3_open_v2(sqlite_db_path.c_str(), &raw, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK) {
        db_ = raw;
    } else if (raw) {
        sqlite3_close(raw);
    }
}

AssistGraph::~AssistGraph() {
    if (db_) {
        sqlite3_close(static_cast<sqlite3*>(db_));
        db_ = nullptr;
    }
}

std::string AssistGraph::normalize_code(const std::string& raw) {
    std::string s = to_upper(raw);
    // Collapse multiple spaces & trim
    std::string clean;
    bool prev_space = false;
    for (char c : s) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (!clean.empty() && !prev_space) clean.push_back(' ');
            prev_space = true;
        } else {
            clean.push_back(c);
            prev_space = false;
        }
    }
    while (!clean.empty() && clean.back() == ' ') clean.pop_back();
    // Strip trailing single-letter revision suffix on MIL-A-8625F -> MIL-A-8625 when looking up base spec
    return clean;
}

bool AssistGraph::load_custom_specs_json(const std::string& json_path) {
    std::ifstream ifs(json_path);
    if (!ifs.is_open()) return false;
    try {
        nlohmann::json j;
        ifs >> j;
        auto pos = json_path.find_last_of("/\\");
        std::string fname = (pos == std::string::npos) ? json_path : json_path.substr(pos + 1);
        const auto& arr = j.is_array() ? j : j.at("specs");
        for (const auto& sj : arr) {
            AssistSpecRecord rec;
            rec.canonical_code = normalize_code(sj.value("canonical_code", ""));
            if (rec.canonical_code.empty()) continue;
            rec.title = sj.value("title", "");
            rec.status = to_upper(sj.value("status", "ACTIVE"));
            rec.superseded_by = sj.value("superseded_by", "");
            rec.category = to_lower(sj.value("category", "finish"));
            rec.allowed_materials = to_lower(sj.value("allowed_materials", "all"));
            rec.process_type = sj.value("process_type", "DeburrWash");
            rec.nadcap_required = sj.value("nadcap_required", false);
            rec.notes = sj.value("notes", "");
            rec.provenance = fname + ":" + rec.canonical_code;
            custom_specs_[rec.canonical_code] = std::move(rec);
        }
        return true;
    } catch (...) {
        return false;
    }
}

bool AssistGraph::lookup(const std::string& raw_code, AssistSpecRecord& out) const {
    auto query_overlay = [&](const std::string& code) -> bool {
        auto it = custom_specs_.find(code);
        if (it != custom_specs_.end()) {
            out = it->second;
            return true;
        }
        return false;
    };

    auto query_exact = [&](const std::string& code) -> bool {
        if (query_overlay(code)) return true;
        if (!db_) return false;
        const char* sql =
            "SELECT canonical_code, title, status, superseded_by, category, "
            "allowed_materials, process_type, nadcap_required, notes "
            "FROM specs WHERE canonical_code = ?1 LIMIT 1;";
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(static_cast<sqlite3*>(db_), sql, -1, &stmt, nullptr) != SQLITE_OK) {
            return false;
        }
        sqlite3_bind_text(stmt, 1, code.c_str(), -1, SQLITE_TRANSIENT);
        bool found = false;
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            auto col_str = [&](int idx) -> std::string {
                const unsigned char* t = sqlite3_column_text(stmt, idx);
                return t ? reinterpret_cast<const char*>(t) : "";
            };
            out.canonical_code = col_str(0);
            out.title = col_str(1);
            out.status = col_str(2);
            out.superseded_by = col_str(3);
            out.category = col_str(4);
            out.allowed_materials = col_str(5);
            out.process_type = col_str(6);
            out.nadcap_required = sqlite3_column_int(stmt, 7) != 0;
            out.notes = col_str(8);
            out.provenance = "assist_db";
            found = true;
        }
        sqlite3_finalize(stmt);
        return found;
    };

    std::string norm = normalize_code(raw_code);
    if (query_exact(norm)) return true;

    // Try stripping single trailing revision letter (e.g., MIL-A-8625F -> MIL-A-8625, AMS 2759G -> AMS 2759)
    if (norm.size() > 4 && std::isalpha(static_cast<unsigned char>(norm.back())) &&
        std::isdigit(static_cast<unsigned char>(norm[norm.size() - 2]))) {
        std::string base = norm.substr(0, norm.size() - 1);
        if (query_exact(base)) return true;
    }

    // Try normalizing hyphen vs space (e.g., AMS2700 -> AMS 2700 or MIL STD 130 -> MIL-STD-130)
    std::string dashed = norm;
    std::replace(dashed.begin(), dashed.end(), ' ', '-');
    if (query_exact(dashed)) return true;

    return false;
}

std::vector<fir::VerifyDiagnostic> AssistGraph::verify_specs(const fir::PartSpec& part) const {
    std::vector<fir::VerifyDiagnostic> diags;
    if (!db_) {
        diags.push_back({
            "ASSIST_DB_UNAVAILABLE",
            "SPEC_000",
            "assist_spec",
            fir::Severity::Critical,
            "Offline DLA ASSIST specification database could not be opened.",
            "",
            "Run build_assist_db.py to generate data/locked/assist_specs.db.",
            "mil_specs",
            {}
        });
        return diags;
    }

    for (size_t i = 0; i < part.mil_specs.size(); ++i) {
        const auto& ms = part.mil_specs[i];
        std::string fpath = "mil_specs[" + std::to_string(i) + "]";

        if (ms.status == fir::SlotStatus::Abstained) {
            diags.push_back({
                "ABSTAIN_SPEC",
                "SPEC_009",
                "abstention",
                fir::Severity::Critical,
                "Specification callout '" + ms.id + "' abstained due to low confidence; manual check required.",
                "raw='" + ms.raw_code + "', confidence=" + std::to_string(ms.confidence),
                "Verify specification identifier on cropped drawing note.",
                fpath,
                ms.crop
            });
            continue;
        }

        AssistSpecRecord rec;
        std::string key = ms.canonical_code.empty() ? ms.raw_code : ms.canonical_code;
        if (!lookup(key, rec)) {
            diags.push_back({
                "SPEC_UNKNOWN_CODE",
                "SPEC_003",
                "assist_spec",
                fir::Severity::Warning,
                "Specification '" + key + "' not found in local signed ASSIST catalog.",
                "raw='" + ms.raw_code + "'",
                "Verify spec code spelling against DLA ASSIST or add approved customer spec to local catalog.",
                fpath,
                ms.crop
            });
            continue;
        }

        // Rule SPEC_001: Canceled / Superseded / Inactive spec check
        if (rec.status == "SUPERSEDED" || rec.status == "CANCELED") {
            diags.push_back({
                "SPEC_SUPERSEDED_OR_CANCELED",
                "SPEC_001",
                "assist_spec",
                fir::Severity::Error,
                "Specification '" + rec.canonical_code + "' (" + rec.title + ") is " + rec.status +
                    (rec.superseded_by.empty() ? "." : (" (superseded by '" + rec.superseded_by + "').")),
                "raw='" + ms.raw_code + "', status=" + rec.status + ", replacement='" + rec.superseded_by + "', provenance=" + rec.provenance,
                rec.superseded_by.empty()
                    ? "Obtain engineering waiver or replace canceled specification."
                    : ("Update TDP callout or issue approved deviation to '" + rec.superseded_by + "'."),
                fpath,
                ms.crop
            });
        }

        // Rule SPEC_002: Alloy vs. Process / Finish compatibility
        if (!material_allowed(rec.allowed_materials, part.material_family)) {
            diags.push_back({
                "SPEC_ALLOY_INCOMPATIBLE",
                "SPEC_002",
                "assist_spec",
                fir::Severity::Critical,
                "Specification '" + rec.canonical_code + "' (" + rec.title + ") applies only to [" +
                    rec.allowed_materials + "], incompatible with part material '" +
                    part.material_alloy + "' (family: " + part.material_family + ").",
                "spec=" + rec.canonical_code + ", allowed=[" + rec.allowed_materials + "], part_family=" + part.material_family + ", provenance=" + rec.provenance,
                "Resolve material/finish contradiction before releasing BOM or quoting outside NADCAP vendor.",
                fpath,
                ms.crop
            });
        }
    }

    // Cross-check real-world DEVCOM copy-paste trap: Polymer AM + Metal Finish contradiction in notes
    bool note_has_polymer_am = false;
    bool note_has_anodize = false;
    for (const auto& n : part.notes) {
        std::string u = to_upper(n);
        if (u.find("POLYMER POWDER BED FUSION") != std::string::npos || u.find("POLYAMIDE") != std::string::npos) {
            note_has_polymer_am = true;
        }
        if (u.find("ANODIZE") != std::string::npos || u.find("MIL-A-8625") != std::string::npos || u.find("MIL-PRF-8625") != std::string::npos) {
            note_has_anodize = true;
        }
    }
    if (note_has_polymer_am && note_has_anodize) {
        diags.push_back({
            "SPEC_PROCESS_FINISH_CONTRADICTION",
            "SPEC_004",
            "assist_spec",
            fir::Severity::Error,
            "Drawing notes specify both Polymer Powder Bed Fusion and Aluminum Hard Anodize (MIL-A-8625/MIL-PRF-8625) without conditional applicability.",
            "Conflicting polymer AM and metallic anodize notes on same part.",
            "Split into distinct part numbers/dash numbers or mark anodize explicitly conditional on 6061-T6 machined option.",
            "notes",
            {}
        });
    }

    return diags;
}

fir::ProcessDAG AssistGraph::compile_process_dag(
    const fir::PartSpec& part,
    const StepGeometrySummary* geom) const {
    fir::ProcessDAG dag;
    dag.part_id = part.part_id;

    // Determine tightest tolerance (mm)
    double tightest_mm = 0.25;
    for (const auto& d : part.dimensions) {
        if (d.status == fir::SlotStatus::Abstained || d.is_basic || d.is_reference) continue;
        double t = fir::to_mm(std::max(d.tol_plus, d.tol_minus), d.unit);
        if (t > 0.0 && t < tightest_mm) tightest_mm = t;
    }
    for (const auto& f : part.gdt_frames) {
        if (f.status == fir::SlotStatus::Abstained) continue;
        double t = fir::to_mm(f.tolerance_val, f.unit);
        if (t > 0.0 && t < tightest_mm) tightest_mm = t;
    }

    // Detect primary forming route from notes/specs
    bool is_polymer_am = (to_lower(part.material_family) == "polymer");
    bool is_metal_am = false;
    bool is_casting = false;
    for (const auto& n : part.notes) {
        std::string u = to_upper(n);
        if (u.find("POLYMER POWDER BED FUSION") != std::string::npos && part.material_family == "polymer") is_polymer_am = true;
        if (u.find("LPBF") != std::string::npos || u.find("LASER POWDER BED") != std::string::npos) is_metal_am = true;
        if (u.find("SAND CAST") != std::string::npos || u.find("CASTING") != std::string::npos) is_casting = true;
    }

    int seq = 10;
    auto push_op = [&](fir::ProcessType pt, fir::BrickClass bc, double cyc, double setup, bool nadcap,
                       const std::string& spec, const std::string& note) {
        fir::ProcessNode node;
        node.op_id = "OP" + std::to_string(seq);
        node.sequence = seq;
        node.process_type = pt;
        node.required_brick = bc;
        node.tightest_tol_mm = tightest_mm;
        node.est_cycle_time_min = cyc;
        node.est_setup_time_min = setup;
        node.nadcap_required = nadcap;
        node.governing_spec = spec;
        node.notes = note;
        if (!dag.nodes.empty()) {
            dag.edges.push_back({dag.nodes.back().op_id, node.op_id});
        }
        dag.nodes.push_back(std::move(node));
        seq += 10;
    };

    // Estimate volume-driven machining cycle time from OCCT STEP if available
    double vol_cm3 = (geom && geom->loaded && geom->bbox_mm.valid) ? (geom->bbox_mm.volume_mm3 / 1000.0) : 50.0;
    int cyl_count = (geom && geom->loaded) ? static_cast<int>(geom->cylinders.size()) : 4;

    if (is_polymer_am) {
        push_op(fir::ProcessType::MetalAM_LPBF, fir::BrickClass::LPBF_Printer,
                std::max(15.0, vol_cm3 * 0.4), 20.0, false, "ASTM F3091", "Polymer PBF build + depowder");
    } else if (is_casting) {
        push_op(fir::ProcessType::SandCasting, fir::BrickClass::SandCast_Furnace,
                90.0, 120.0, false, "AMS 2175", "Near-net sand casting pour + shakeout");
        push_op(fir::ProcessType::Machining5Axis, fir::BrickClass::HMC_5Axis,
                std::max(25.0, vol_cm3 * 0.25 + cyl_count * 2.5), 45.0, false, part.standard_year,
                "Finish 5-axis CNC machining of cast datums & bores");
    } else if (is_metal_am) {
        push_op(fir::ProcessType::MetalAM_LPBF, fir::BrickClass::LPBF_Printer,
                std::max(60.0, vol_cm3 * 1.2), 45.0, true, "AMS 7003", "Metal LPBF build + stress relief");
        push_op(fir::ProcessType::Machining5Axis, fir::BrickClass::HMC_5Axis,
                std::max(20.0, cyl_count * 3.0), 30.0, false, part.standard_year,
                "Post-AM datum & critical bore finish machining");
    } else {
        // Default subtractive precision machining
        bool needs_5axis = (tightest_mm <= 0.05 || cyl_count >= 6 || part.gdt_frames.size() >= 3);
        push_op(needs_5axis ? fir::ProcessType::Machining5Axis : fir::ProcessType::Machining3Axis,
                needs_5axis ? fir::BrickClass::HMC_5Axis : fir::BrickClass::VMC_3Axis,
                std::max(12.0, vol_cm3 * 0.18 + cyl_count * 2.0),
                needs_5axis ? 35.0 : 20.0,
                false, part.standard_year,
                needs_5axis ? "5-axis precision CNC machining" : "3-axis CNC machining");
    }

    // Add Deburr/Wash before special processes
    push_op(fir::ProcessType::DeburrWash, fir::BrickClass::Operator_Station, 5.0, 5.0, false, "", "Edge break, deburr, ultrasonic wash");

    // Append MIL-SPEC special processes (Heat Treat -> Finish/Coat -> NDT)
    std::vector<AssistSpecRecord> ht_specs, fin_specs, ndt_specs;
    for (const auto& ms : part.mil_specs) {
        if (ms.status == fir::SlotStatus::Abstained) continue;
        AssistSpecRecord rec;
        if (!lookup(ms.canonical_code.empty() ? ms.raw_code : ms.canonical_code, rec)) continue;
        if (rec.category == "heat_treat") ht_specs.push_back(rec);
        else if (rec.category == "finish" || rec.category == "coating" || rec.category == "welding") fin_specs.push_back(rec);
        else if (rec.category == "ndt") ndt_specs.push_back(rec);
    }

    for (const auto& s : ht_specs) {
        push_op(fir::ProcessType::HeatTreat, fir::BrickClass::HeatTreat_Oven, 120.0, 30.0, s.nadcap_required, s.canonical_code, s.title);
    }
    for (const auto& s : fin_specs) {
        fir::ProcessType pt = process_from_str(s.process_type);
        fir::BrickClass bc = (pt == fir::ProcessType::Welding) ? fir::BrickClass::Weld_Cell : fir::BrickClass::Operator_Station;
        push_op(pt, bc, 25.0, 15.0, s.nadcap_required, s.canonical_code, s.title);
    }
    for (const auto& s : ndt_specs) {
        fir::ProcessType pt = process_from_str(s.process_type);
        fir::BrickClass bc = (pt == fir::ProcessType::NDT_CT) ? fir::BrickClass::CT_Scanner : fir::BrickClass::CMM_Cell;
        push_op(pt, bc, 20.0, 10.0, s.nadcap_required, s.canonical_code, s.title);
    }

    // Final CMM Metrology & AS9102 FAIR Gate
    push_op(fir::ProcessType::CMM_Inspection, fir::BrickClass::CMM_Cell,
            std::max(8.0, static_cast<double>(part.gdt_frames.size() * 2 + cyl_count)), 15.0,
            false, "AS9102", "Automated CMM metrology & First Article verification");

    return dag;
}

} // namespace printguard
