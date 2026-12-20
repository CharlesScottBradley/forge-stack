#pragma once

#include "brick_catalog.hpp"
#include "fir/types.hpp"
#include "soa_des_engine.hpp"
#include <string>

namespace forge_ecs {

// Export a FactoryGraph (and optional SimResult bottleneck utilization overlay) to a valid OpenUSD (.usda) scene
// compatible with NVIDIA Omniverse, Isaac Sim, and Visual Components USD importers.
bool export_factory_to_usda(
    const fir::FactoryGraph& fg,
    const BrickCatalog& catalog,
    const std::string& out_path,
    const SimResult* sim_overlay = nullptr);

} // namespace forge_ecs
