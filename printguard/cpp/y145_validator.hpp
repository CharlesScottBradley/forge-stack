#pragma once

#include "fir/types.hpp"
#include <vector>

namespace printguard {

class Y145Validator {
public:
    std::vector<fir::VerifyDiagnostic> validate(const fir::PartSpec& part) const;
};

} // namespace printguard
