#pragma once

#include "fir/types.hpp"
#include "step_checker.hpp"
#include <string>
#include <vector>

namespace printguard {

struct ShopMandatoryTrigger {
    std::string rule_id;
    std::string description;
    std::string material_family;       // optional filter ("all" or specific family)
    double max_tolerance_mm = 0.0;     // trigger if tightest tol <= this (>0 activates)
    std::string required_spec_substring; // e.g., "AS9102", "ASTM E1417", "NADCAP"
    std::string severity = "Warning";  // Warning | Error | Critical
};

struct ShopRulesConfig {
    std::string shop_id;
    std::string source_file;
    bool loaded = false;
    double max_x_mm = 0.0;
    double max_y_mm = 0.0;
    double max_z_mm = 0.0;
    double min_internal_fillet_radius_mm = 0.0;
    std::vector<std::string> prohibited_material_families;
    std::vector<std::string> prohibited_alloys;
    std::vector<ShopMandatoryTrigger> mandatory_triggers;
};

class ShopRuleEngine {
public:
    bool load_json(const std::string& json_path);
    const ShopRulesConfig& config() const { return cfg_; }
    bool is_loaded() const { return cfg_.loaded; }

    // Evaluates shop-floor capability & customer quality gates (SHOP_001..SHOP_004):
    //   SHOP_001: Part bounding envelope exceeds shop machine X/Y/Z travel
    //   SHOP_002: Internal corner/fillet radius below shop minimum cutter radius
    //   SHOP_003: Prohibited / uncertified alloy or material family for this cell
    //   SHOP_004: Mandatory customer/prime quality, FAIR, NADCAP, or NDT trigger missing
    std::vector<fir::VerifyDiagnostic> evaluate(
        const fir::PartSpec& part,
        const StepGeometrySummary* geom = nullptr) const;

private:
    ShopRulesConfig cfg_;
};

} // namespace printguard
