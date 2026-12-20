#include "weld_bom_validator.hpp"

#include <algorithm>
#include <cctype>
#include <set>
#include <string>

namespace printguard {

namespace {

std::string upper_copy(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

bool is_weld_spec_code(const std::string& raw) {
    std::string u = upper_copy(raw);
    return u.find("AWS D17") != std::string::npos ||
           u.find("AWS D1.") != std::string::npos ||
           u.find("AWS D14") != std::string::npos ||
           u.find("MIL-STD-2219") != std::string::npos ||
           u.find("MIL-W-") != std::string::npos ||
           u.find("NAVSEA S9074") != std::string::npos ||
           u.find("AMS 2680") != std::string::npos ||
           u.find("AMS 2681") != std::string::npos ||
           u.find("AMS 2685") != std::string::npos ||
           u.find("AMS 2694") != std::string::npos ||
           u.find("SAE AMS-W-") != std::string::npos;
}

std::string infer_filler_family(const std::string& filler_u) {
    if (filler_u.empty()) return "";
    if (filler_u.find("4043") != std::string::npos || filler_u.find("5356") != std::string::npos ||
        filler_u.find("2319") != std::string::npos || filler_u.find("4047") != std::string::npos) return "aluminum";
    if (filler_u.find("308") != std::string::npos || filler_u.find("309") != std::string::npos ||
        filler_u.find("316") != std::string::npos || filler_u.find("17-4") != std::string::npos ||
        filler_u.find("630") != std::string::npos) return "stainless";
    if (filler_u.find("ERTI") != std::string::npos || filler_u.find("TI-6AL") != std::string::npos) return "titanium";
    if (filler_u.find("ERNICR") != std::string::npos || filler_u.find("INCONEL") != std::string::npos ||
        filler_u.find("718") != std::string::npos || filler_u.find("625") != std::string::npos) return "nickel";
    if (filler_u.find("ER70S") != std::string::npos || filler_u.find("ER80S") != std::string::npos ||
        filler_u.find("ER100S") != std::string::npos || filler_u.find("4130") != std::string::npos) return "steel";
    return "";
}

std::string infer_mat_family_text(const std::string& raw) {
    std::string u = upper_copy(raw);
    if (u.find("6061") != std::string::npos || u.find("7075") != std::string::npos ||
        u.find("2024") != std::string::npos || u.find("ALUMIN") != std::string::npos) return "aluminum";
    if (u.find("17-4") != std::string::npos || u.find("316") != std::string::npos ||
        u.find("304") != std::string::npos || u.find("STAINLESS") != std::string::npos) return "stainless";
    if (u.find("TI-6AL") != std::string::npos || u.find("TITANIUM") != std::string::npos) return "titanium";
    if (u.find("INCONEL") != std::string::npos || u.find("NICKEL") != std::string::npos) return "nickel";
    if (u.find("POLYAMIDE") != std::string::npos || u.find("PA12") != std::string::npos ||
        u.find("PEEK") != std::string::npos || u.find("ULTEM") != std::string::npos ||
        u.find("POLYMER") != std::string::npos) return "polymer";
    if (u.find("4340") != std::string::npos || u.find("4140") != std::string::npos ||
        u.find("4130") != std::string::npos || u.find("STEEL") != std::string::npos) return "steel";
    return "";
}

} // namespace

std::vector<fir::VerifyDiagnostic> WeldBomValidator::validate(const fir::PartSpec& part) const {
    std::vector<fir::VerifyDiagnostic> diags;

    // Check whether any governing welding specification is present on the drawing
    bool has_part_weld_spec = false;
    for (const auto& ms : part.mil_specs) {
        if (is_weld_spec_code(ms.canonical_code) || is_weld_spec_code(ms.raw_code)) {
            has_part_weld_spec = true;
            break;
        }
    }
    if (!has_part_weld_spec) {
        for (const auto& note : part.notes) {
            if (is_weld_spec_code(note)) {
                has_part_weld_spec = true;
                break;
            }
        }
    }

    std::string alloy_u = upper_copy(part.material_alloy);
    std::string fam_u = upper_copy(part.material_family);

    for (size_t i = 0; i < part.weld_callouts.size(); ++i) {
        const auto& wc = part.weld_callouts[i];
        std::string fpath = "weld_callouts[" + std::to_string(i) + "]";

        // WELD_003: Abstained or non-positive weld size
        if (wc.status == fir::SlotStatus::Abstained) {
            diags.push_back({
                "WELD_ABSTAINED",
                "WELD_003",
                "abstention",
                fir::Severity::Warning,
                "Weld callout '" + wc.id + "' abstained due to low visual certainty; human weld engineer review required.",
                wc.source_text,
                "Inspect cropped weld symbol region.",
                fpath,
                wc.crop
            });
            continue;
        }

        if (wc.size_mm <= 0.0) {
            diags.push_back({
                "WELD_INVALID_SIZE",
                "WELD_003",
                "weld",
                fir::Severity::Error,
                "Weld callout '" + wc.id + "' specifies non-positive weld size (" + std::to_string(wc.size_mm) + " mm).",
                wc.source_text,
                "Specify positive leg/throat dimension per AWS A2.4.",
                fpath,
                wc.crop
            });
        }

        // WELD_001: Unweldable aerospace alloy (7075 / 2024 fusion weld hot-cracking) or polymer metallic arc weld
        std::string proc_u = upper_copy(wc.process);
        bool is_fusion = (proc_u != "FSW");
        if (is_fusion && (alloy_u.find("7075") != std::string::npos || alloy_u.find("2024") != std::string::npos)) {
            diags.push_back({
                "WELD_UNWELDABLE_ALLOY",
                "WELD_001",
                "weld",
                fir::Severity::Critical,
                "Fusion welding (" + wc.process + ") called out on hot-crack-prone alloy '" + part.material_alloy + "' (weld '" + wc.id + "').",
                "alloy=" + part.material_alloy + ", process=" + wc.process,
                "7075-T6 and 2024-T3 are non-fusion-weldable aerospace alloys; switch to 6061-T6/5052/2219, mechanical fasteners, or qualified FSW.",
                fpath,
                wc.crop
            });
        }
        if (fam_u == "POLYMER" && (proc_u == "GTAW" || proc_u == "GMAW" || proc_u == "EBW" || proc_u == "SMAW")) {
            diags.push_back({
                "WELD_POLYMER_ARC_CONFLICT",
                "WELD_001",
                "weld",
                fir::Severity::Critical,
                "Metallic arc/beam welding (" + wc.process + ") called out on polymer part ('" + part.material_alloy + "').",
                "material_family=polymer, process=" + wc.process,
                "Remove metallic weld callout or correct base material.",
                fpath,
                wc.crop
            });
        }

        // WELD_001: Filler alloy family mismatch against base material family
        std::string filler_fam = infer_filler_family(upper_copy(wc.filler_alloy));
        if (!filler_fam.empty() && !part.material_family.empty() && part.material_family != "unknown" &&
            filler_fam != part.material_family) {
            // Allow nickel filler on stainless/steel dissimilar joints only when noted; otherwise flag
            if (!(filler_fam == "nickel" && (part.material_family == "stainless" || part.material_family == "steel"))) {
                diags.push_back({
                    "WELD_FILLER_MISMATCH",
                    "WELD_001",
                    "weld",
                    fir::Severity::Error,
                    "Weld filler '" + wc.filler_alloy + "' (" + filler_fam + ") is incompatible with base material family '" + part.material_family + "'.",
                    "filler=" + wc.filler_alloy + ", base=" + part.material_alloy,
                    "Match filler metal to base alloy per AWS D17.1.",
                    fpath,
                    wc.crop
                });
            }
        }

        // WELD_002: Missing welding qualification standard
        bool has_spec = has_part_weld_spec || is_weld_spec_code(wc.governing_spec);
        if (!has_spec) {
            diags.push_back({
                "WELD_MISSING_QUAL_SPEC",
                "WELD_002",
                "weld",
                fir::Severity::Error,
                "Weld callout '" + wc.id + "' has no governing aerospace/defense welding specification (e.g. AWS D17.1, NAVSEA S9074, MIL-STD-2219).",
                wc.source_text,
                "Add governing weld specification and weld class (e.g. AWS D17.1 Class A/B) to drawing notes.",
                fpath,
                wc.crop
            });
        }
    }

    // --- Parts List / BOM Table Verification (BOM_001..BOM_002) ---
    std::set<int> seen_find_nos;
    for (size_t i = 0; i < part.bom_items.size(); ++i) {
        const auto& bi = part.bom_items[i];
        std::string fpath = "bom_items[" + std::to_string(i) + "]";

        if (bi.find_no <= 0 || seen_find_nos.count(bi.find_no)) {
            diags.push_back({
                "BOM_FIND_NO_CONFLICT",
                "BOM_001",
                "bom",
                fir::Severity::Error,
                "BOM item has duplicate or invalid find number (" + std::to_string(bi.find_no) + ") for part '" + bi.part_number + "'.",
                bi.source_text,
                "Assign unique positive ASME Y14.34 find numbers to every parts-list row.",
                fpath,
                bi.crop
            });
        }
        seen_find_nos.insert(bi.find_no);

        if (bi.quantity <= 0 || bi.part_number.empty()) {
            diags.push_back({
                "BOM_INVALID_ROW",
                "BOM_001",
                "bom",
                fir::Severity::Error,
                "BOM item find #" + std::to_string(bi.find_no) + " has missing part number or non-positive quantity (" + std::to_string(bi.quantity) + ").",
                bi.source_text,
                "Correct part number and quantity required in parts list.",
                fpath,
                bi.crop
            });
        }

        // BOM_002: If a BOM row matches the part_id itself and declares a conflicting material family
        if (!bi.part_number.empty() && bi.part_number == part.part_id && !bi.material.empty()) {
            std::string bom_fam = infer_mat_family_text(bi.material);
            if (!bom_fam.empty() && !part.material_family.empty() && part.material_family != "unknown" &&
                bom_fam != part.material_family) {
                diags.push_back({
                    "BOM_MATERIAL_CONTRADICTION",
                    "BOM_002",
                    "bom",
                    fir::Severity::Error,
                    "BOM material '" + bi.material + "' (" + bom_fam + ") contradicts title-block/notes material '" + part.material_alloy + "' (" + part.material_family + ").",
                    "bom_material=" + bi.material + ", part_material=" + part.material_alloy,
                    "Reconcile parts list material specification with drawing notes.",
                    fpath,
                    bi.crop
                });
            }
        }
    }

    return diags;
}

} // namespace printguard
