#pragma once

#include "fir/types.hpp"
#include <vector>

namespace printguard {

// Deterministic AWS A2.4 weld-symbol & Parts-List / BOM cross-verification:
//   WELD_001: Base-alloy weldability & filler compatibility (e.g. 7075-T6 / 2024-T3 hot-crack trap, polymer arc-weld, filler mismatch)
//   WELD_002: Missing aerospace/defense welding qualification standard (AWS D17.1 / D17.2 / D1.1 / D1.2 / D1.6 / NAVSEA S9074 / MIL-STD-2219)
//   WELD_003: Degenerate weld size (<=0) or abstained weld symbol propagation
//   BOM_001: Duplicate find numbers, zero/negative quantity, or empty part numbers in Parts List / BOM
//   BOM_002: BOM vs. title-block material contradiction or unfilled release placeholder fields
class WeldBomValidator {
public:
    std::vector<fir::VerifyDiagnostic> validate(const fir::PartSpec& part) const;
};

} // namespace printguard
