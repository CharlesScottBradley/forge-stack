#include "custom_overlay.hpp"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace printguard {

namespace {

std::string to_lower_str(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string to_upper_str(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

std::string fmt3(double v) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(3) << v;
    return oss.str();
}

std::string basename_of(const std::string& p) {
    auto pos = p.find_last_of("/\\");
    return (pos == std::string::npos) ? p : p.substr(pos + 1);
}

fir::Severity severity_from_str(const std::string& s) {
    std::string u = to_upper_str(s);
    if (u == "CRITICAL") return fir::Severity::Critical;
    if (u == "ERROR") return fir::Severity::Error;
    if (u == "INFO") return fir::Severity::Info;
    return fir::Severity::Warning;
}

} // namespace

bool ShopRuleEngine::load_json(const std::string& json_path) {
    std::ifstream ifs(json_path);
    if (!ifs.is_open()) return false;
    try {
        nlohmann::json j;
        ifs >> j;
        cfg_ = ShopRulesConfig{};
        cfg_.source_file = basename_of(json_path);
        cfg_.shop_id = j.value("shop_id", "CUSTOM_SHOP");
        if (j.contains("max_envelope_mm") && j["max_envelope_mm"].is_array() && j["max_envelope_mm"].size() == 3) {
            cfg_.max_x_mm = j["max_envelope_mm"][0].get<double>();
            cfg_.max_y_mm = j["max_envelope_mm"][1].get<double>();
            cfg_.max_z_mm = j["max_envelope_mm"][2].get<double>();
        }
        cfg_.min_internal_fillet_radius_mm = j.value("min_internal_fillet_radius_mm", 0.0);
        if (j.contains("prohibited_material_families") && j["prohibited_material_families"].is_array()) {
            for (const auto& f : j["prohibited_material_families"]) {
                cfg_.prohibited_material_families.push_back(to_lower_str(f.get<std::string>()));
            }
        }
        if (j.contains("prohibited_alloys") && j["prohibited_alloys"].is_array()) {
            for (const auto& a : j["prohibited_alloys"]) {
                cfg_.prohibited_alloys.push_back(to_upper_str(a.get<std::string>()));
            }
        }
        if (j.contains("mandatory_triggers") && j["mandatory_triggers"].is_array()) {
            for (const auto& tj : j["mandatory_triggers"]) {
                ShopMandatoryTrigger t;
                t.rule_id = tj.value("rule_id", "TRIG_1");
                t.description = tj.value("description", "");
                t.material_family = to_lower_str(tj.value("material_family", "all"));
                t.max_tolerance_mm = tj.value("max_tolerance_mm", 0.0);
                t.required_spec_substring = to_upper_str(tj.value("required_spec_substring", ""));
                t.severity = tj.value("severity", "Warning");
                cfg_.mandatory_triggers.push_back(std::move(t));
            }
        }
        cfg_.loaded = true;
        return true;
    } catch (...) {
        cfg_.loaded = false;
        return false;
    }
}

std::vector<fir::VerifyDiagnostic> ShopRuleEngine::evaluate(
    const fir::PartSpec& part,
    const StepGeometrySummary* geom) const {
    std::vector<fir::VerifyDiagnostic> diags;
    if (!cfg_.loaded) return diags;

    std::string prov_prefix = cfg_.source_file + ":";

    // SHOP_001: Shop machine X/Y/Z travel envelope check (sorted extents allow any 90-deg fixture orientation)
    if (cfg_.max_x_mm > 0.0 && cfg_.max_y_mm > 0.0 && cfg_.max_z_mm > 0.0) {
        fir::BoundingBox3D bb = (geom && geom->loaded && geom->bbox_mm.valid) ? geom->bbox_mm : part.bbox_mm;
        if (bb.valid) {
            std::array<double, 3> p_ext = {bb.dx_mm, bb.dy_mm, bb.dz_mm};
            std::array<double, 3> s_ext = {cfg_.max_x_mm, cfg_.max_y_mm, cfg_.max_z_mm};
            std::sort(p_ext.begin(), p_ext.end());
            std::sort(s_ext.begin(), s_ext.end());
            if (p_ext[0] > s_ext[0] + 0.05 || p_ext[1] > s_ext[1] + 0.05 || p_ext[2] > s_ext[2] + 0.05) {
                diags.push_back({
                    "SHOP_ENVELOPE_EXCEEDED",
                    "SHOP_001",
                    "shop_rule",
                    fir::Severity::Error,
                    "Part envelope [" + fmt3(p_ext[2]) + " x " + fmt3(p_ext[1]) + " x " + fmt3(p_ext[0]) +
                        " mm] exceeds shop '" + cfg_.shop_id + "' max machine travel [" +
                        fmt3(s_ext[2]) + " x " + fmt3(s_ext[1]) + " x " + fmt3(s_ext[0]) + " mm].",
                    "provenance=" + prov_prefix + "max_envelope_mm",
                    "Route part to larger-envelope machining center or decline bid for this cell.",
                    "bbox_mm",
                    {}
                });
            }
        }
    }

    // SHOP_002: Minimum internal fillet / corner cutter radius check
    if (cfg_.min_internal_fillet_radius_mm > 0.0) {
        double min_found = 1e9;
        std::string fpath = "dimensions";
        for (size_t i = 0; i < part.dimensions.size(); ++i) {
            const auto& d = part.dimensions[i];
            if (d.status == fir::SlotStatus::Abstained || d.dim_type != fir::DimensionType::Radius) continue;
            double r_mm = fir::to_mm(d.nominal, d.unit);
            if (r_mm > 0.0 && r_mm < min_found) {
                min_found = r_mm;
                fpath = "dimensions[" + std::to_string(i) + "]";
            }
        }
        if (geom && geom->loaded) {
            for (double r : geom->fillet_radii_mm) {
                if (r > 0.0 && r < min_found) {
                    min_found = r;
                    fpath = "step_fillet_radii";
                }
            }
        }
        if (min_found < 1e8 && min_found + 1e-4 < cfg_.min_internal_fillet_radius_mm) {
            diags.push_back({
                "SHOP_MIN_FILLET_RADIUS_VIOLATION",
                "SHOP_002",
                "shop_rule",
                fir::Severity::Error,
                "Minimum fillet radius (" + fmt3(min_found) + " mm) is smaller than shop '" + cfg_.shop_id +
                    "' minimum standard endmill radius (" + fmt3(cfg_.min_internal_fillet_radius_mm) + " mm).",
                "provenance=" + prov_prefix + "min_internal_fillet_radius_mm, found_r_mm=" + fmt3(min_found),
                "Request corner relief / larger fillet radius deviation or add EDM / micro-milling op.",
                fpath,
                {}
            });
        }
    }

    // SHOP_003: Prohibited or uncertified shop material family / alloy
    std::string p_fam = to_lower_str(part.material_family);
    std::string p_alloy = to_upper_str(part.material_alloy);
    bool mat_blocked = false;
    std::string block_reason;
    for (const auto& pf : cfg_.prohibited_material_families) {
        if (!pf.empty() && p_fam == pf) {
            mat_blocked = true;
            block_reason = "material_family=" + pf;
            break;
        }
    }
    if (!mat_blocked) {
        for (const auto& pa : cfg_.prohibited_alloys) {
            if (!pa.empty() && p_alloy.find(pa) != std::string::npos) {
                mat_blocked = true;
                block_reason = "alloy=" + pa;
                break;
            }
        }
    }
    if (mat_blocked) {
        diags.push_back({
            "SHOP_PROHIBITED_MATERIAL",
            "SHOP_003",
            "shop_rule",
            fir::Severity::Critical,
            "Part material '" + part.material_alloy + "' (" + part.material_family +
                ") is prohibited or uncertified for shop '" + cfg_.shop_id + "'.",
            "provenance=" + prov_prefix + "prohibited_materials, match=" + block_reason,
            "No-bid or route to an approved material-qualified facility.",
            "material_alloy",
            {}
        });
    }

    // SHOP_004: Mandatory customer/prime quality, NADCAP, NDT, or FAIR triggers
    double tightest_mm = 1e9;
    for (const auto& d : part.dimensions) {
        if (d.status == fir::SlotStatus::Abstained || d.is_basic || d.is_reference) continue;
        double t = fir::to_mm(std::max(d.tol_plus, d.tol_minus), d.unit);
        if (t > 0.0 && t < tightest_mm) tightest_mm = t;
    }
    for (const auto& g : part.gdt_frames) {
        if (g.status == fir::SlotStatus::Abstained) continue;
        double t = fir::to_mm(g.tolerance_val, g.unit);
        if (t > 0.0 && t < tightest_mm) tightest_mm = t;
    }

    std::string all_spec_text;
    for (const auto& ms : part.mil_specs) {
        all_spec_text += " " + to_upper_str(ms.raw_code) + " " + to_upper_str(ms.canonical_code);
    }
    for (const auto& n : part.notes) {
        all_spec_text += " " + to_upper_str(n);
    }

    for (const auto& trig : cfg_.mandatory_triggers) {
        bool fam_match = (trig.material_family.empty() || trig.material_family == "all" || trig.material_family == p_fam);
        if (!fam_match) continue;
        bool tol_match = (trig.max_tolerance_mm <= 0.0) || (tightest_mm <= trig.max_tolerance_mm + 1e-6);
        if (!tol_match) continue;
        if (!trig.required_spec_substring.empty() &&
            all_spec_text.find(trig.required_spec_substring) == std::string::npos) {
            diags.push_back({
                "SHOP_MANDATORY_CUSTOMER_TRIGGER",
                "SHOP_004",
                "shop_rule",
                severity_from_str(trig.severity),
                "Customer/shop quality rule '" + trig.rule_id + "' (" + trig.description +
                    ") requires '" + trig.required_spec_substring + "', which is missing from TDP notes/specs.",
                "provenance=" + prov_prefix + trig.rule_id + ", tightest_tol_mm=" +
                    (tightest_mm < 1e8 ? fmt3(tightest_mm) : "none"),
                "Add required quality/NDT/FAIR callout '" + trig.required_spec_substring + "' or obtain customer waiver.",
                "mil_specs",
                {}
            });
        }
    }

    return diags;
}

} // namespace printguard
