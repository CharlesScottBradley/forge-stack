#pragma once

#include "fir/types.hpp"
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace printguard {

struct SkillRule {
    std::string rule_id;
    std::string family_branch; // e.g., "Root", "Machining5Axis", "MetalAM_LPBF", "SandCasting", "Defense_NAVSEA"
    std::string description;
    std::function<std::vector<fir::VerifyDiagnostic>(const fir::PartSpec&, const fir::ProcessDAG&)> check;
};

// Inherited family-level verification tree (zero-retraining rule promotion)
class VerificationSkillTree {
public:
    VerificationSkillTree();

    void register_rule(SkillRule rule);
    void load_promoted_rules_json(const std::string& json_path);
    std::vector<fir::VerifyDiagnostic> evaluate(const fir::PartSpec& part, const fir::ProcessDAG& dag) const;
    std::vector<std::string> active_branches_for(const fir::PartSpec& part, const fir::ProcessDAG& dag) const;

private:
    std::vector<SkillRule> rules_;
};

} // namespace printguard
