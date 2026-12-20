#pragma once

#include "fir/types.hpp"
#include <optional>
#include <string>
#include <vector>

namespace forge_ecs {

struct CatalogBrick {
    fir::BrickSpec spec;
    std::string vendor;
    std::string display_name;
    double height_m = 2.5;
    double clearance_m = 0.8;        // Maintenance / forklift aisle perimeter clearance
    double floor_load_kg_m2 = 800.0; // Structural slab requirement
    double compressed_air_cfm = 5.0;
    double lead_time_weeks_std = 2.0;
    double speed_multiplier = 1.0;   // Cycle time divisor (>1.0 = faster high-end machine)
    double max_tol_capability_mm = 0.05;
    double power_supply_kva = 0.0;   // >0 only for Power_Drop utility bus bricks
    int buffer_capacity_parts = 0;   // >0 only for Buffer_Rack bricks
    int batch_size = 1;              // >1 for batch processes (HeatTreat_Oven, SandCast_Furnace, CT_Scanner)
    double max_batch_wait_min = 0.0; // Max wait before flushing a partial furnace/NDT batch
    bool supports_rework = false;
    bool supports_npi = false;
};

class BrickCatalog {
public:
    BrickCatalog();

    const std::vector<CatalogBrick>& all() const { return bricks_; }
    std::optional<CatalogBrick> find_by_sku(const std::string& sku) const;
    CatalogBrick default_for_class(fir::BrickClass bc) const;
    std::vector<CatalogBrick> by_class(fir::BrickClass bc) const;

private:
    std::vector<CatalogBrick> bricks_;
};

} // namespace forge_ecs
