#pragma once

#include "brick_catalog.hpp"
#include "fir/types.hpp"
#include <string>
#include <vector>

namespace forge_ecs {

struct SpatialViolation {
    std::string rule_id; // SPATIAL_001 (out-of-bounds), SPATIAL_002 (collision/clearance), SPATIAL_003 (power), SPATIAL_004 (slab), SPATIAL_005 (npi_isolation)
    std::string instance_a;
    std::string instance_b;
    std::string message;
};

struct SpatialReport {
    bool valid = true;
    double used_footprint_m2 = 0.0;
    double shell_area_m2 = 0.0;
    double floor_utilization = 0.0;
    double total_power_demand_kva = 0.0;
    double total_power_supply_kva = 0.0;
    double total_capex_usd = 0.0;
    double max_floor_load_kg_m2 = 0.0;
    double mean_dag_travel_m = 0.0;
    int collision_count = 0;
    int out_of_bounds_count = 0;
    bool has_rework_offramp = false;
    bool has_npi_fastline = false;
    std::vector<SpatialViolation> violations;
};

struct FacilityConstraints {
    double max_slab_load_kg_m2 = 2500.0;
    double required_power_margin = 1.10; // 10% headroom above total kVA demand
    double aisle_width_m = 2.4;          // Forklift / AGV main corridor width
};

// Verify continuous 2D OBB clearance, shell bounds, 480V kVA utility budget, slab load, and NPI lane separation.
SpatialReport verify_factory_spatial(
    const fir::FactoryGraph& fg,
    const BrickCatalog& catalog,
    const FacilityConstraints& limits = FacilityConstraints{});

// Deterministically pack PlacedBricks onto a clean zoned factory floor (Serial bays, Utility edge, Rework off-ramp, Isolated NPI Fast-Line).
fir::FactoryGraph pack_factory_floor(
    const fir::FactoryGraph& input,
    const BrickCatalog& catalog,
    const FacilityConstraints& limits = FacilityConstraints{});

} // namespace forge_ecs
