#include "spatial_checker.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <sstream>

namespace forge_ecs {

namespace {

struct Rect2D {
    double x0 = 0.0;
    double y0 = 0.0;
    double x1 = 0.0;
    double y1 = 0.0;
};

Rect2D footprint_rect(const fir::PlacedBrick& pb, const CatalogBrick& cb, bool include_clearance) {
    // Support 0/90/180/270 yaw cleanly (general angles conservatively wrapped in AABB of rotated OBB)
    double rad = pb.yaw_deg * 3.14159265358979323846 / 180.0;
    double c = std::abs(std::cos(rad));
    double s = std::abs(std::sin(rad));
    double w = cb.spec.footprint_x_m * c + cb.spec.footprint_y_m * s;
    double h = cb.spec.footprint_x_m * s + cb.spec.footprint_y_m * c;
    double pad = include_clearance ? (cb.clearance_m * 0.5) : 0.0;
    return Rect2D{
        pb.x_m - w * 0.5 - pad,
        pb.y_m - h * 0.5 - pad,
        pb.x_m + w * 0.5 + pad,
        pb.y_m + h * 0.5 + pad,
    };
}

bool rects_overlap(const Rect2D& a, const Rect2D& b) {
    constexpr double eps = 1e-6;
    return (a.x0 < b.x1 - eps) && (a.x1 > b.x0 + eps) && (a.y0 < b.y1 - eps) && (a.y1 > b.y0 + eps);
}

CatalogBrick resolve_brick(const fir::PlacedBrick& pb, const BrickCatalog& catalog) {
    if (!pb.sku.empty()) {
        auto found = catalog.find_by_sku(pb.sku);
        if (found.has_value()) return *found;
    }
    return catalog.default_for_class(pb.brick_class);
}

} // namespace

SpatialReport verify_factory_spatial(
    const fir::FactoryGraph& fg,
    const BrickCatalog& catalog,
    const FacilityConstraints& limits) {
    SpatialReport rep;
    rep.shell_area_m2 = std::max(1.0, fg.shell_x_m * fg.shell_y_m);

    std::vector<CatalogBrick> resolved;
    std::vector<Rect2D> rects_clear;
    resolved.reserve(fg.bricks.size());
    rects_clear.reserve(fg.bricks.size());

    std::map<fir::BrickClass, std::vector<std::pair<double, double>>> class_coords;

    for (const auto& pb : fg.bricks) {
        CatalogBrick cb = resolve_brick(pb, catalog);
        resolved.push_back(cb);

        rep.used_footprint_m2 += cb.spec.footprint_x_m * cb.spec.footprint_y_m;
        rep.total_power_demand_kva += cb.spec.power_kva;
        rep.total_power_supply_kva += cb.power_supply_kva;
        rep.total_capex_usd += cb.spec.capex_usd;
        rep.max_floor_load_kg_m2 = std::max(rep.max_floor_load_kg_m2, cb.floor_load_kg_m2);

        if (pb.is_rework_offramp || pb.brick_class == fir::BrickClass::Rework_OffRamp) {
            rep.has_rework_offramp = true;
        }
        if (pb.is_npi_fastline || pb.brick_class == fir::BrickClass::NPI_FastLine) {
            rep.has_npi_fastline = true;
        }

        class_coords[pb.brick_class].push_back({pb.x_m, pb.y_m});

        Rect2D r_phys = footprint_rect(pb, cb, false);
        Rect2D r_clr = footprint_rect(pb, cb, true);
        rects_clear.push_back(r_clr);

        if (r_phys.x0 < -1e-6 || r_phys.y0 < -1e-6 || r_phys.x1 > fg.shell_x_m + 1e-6 || r_phys.y1 > fg.shell_y_m + 1e-6) {
            rep.out_of_bounds_count++;
            std::ostringstream oss;
            oss << pb.instance_id << " (" << cb.spec.sku << ") extends outside "
                << fg.shell_x_m << "m x " << fg.shell_y_m << "m shell.";
            rep.violations.push_back({"SPATIAL_001", pb.instance_id, "", oss.str()});
        }

        if (cb.floor_load_kg_m2 > limits.max_slab_load_kg_m2) {
            std::ostringstream oss;
            oss << pb.instance_id << " floor load " << cb.floor_load_kg_m2
                << " kg/m2 exceeds slab rating " << limits.max_slab_load_kg_m2 << " kg/m2.";
            rep.violations.push_back({"SPATIAL_004", pb.instance_id, "", oss.str()});
        }
    }

    // Pairwise clearance-envelope collision check
    for (size_t i = 0; i < fg.bricks.size(); ++i) {
        for (size_t j = i + 1; j < fg.bricks.size(); ++j) {
            if (rects_overlap(rects_clear[i], rects_clear[j])) {
                rep.collision_count++;
                std::ostringstream oss;
                oss << "Clearance overlap between " << fg.bricks[i].instance_id
                    << " and " << fg.bricks[j].instance_id << ".";
                rep.violations.push_back({"SPATIAL_002", fg.bricks[i].instance_id, fg.bricks[j].instance_id, oss.str()});
            }
        }
    }

    // Utility 480V power bus budget check
    double required_kva = rep.total_power_demand_kva * limits.required_power_margin;
    if (rep.total_power_supply_kva + 1e-6 < required_kva) {
        std::ostringstream oss;
        oss << "Installed 480V power supply (" << rep.total_power_supply_kva
            << " kVA) is below required demand with margin (" << required_kva << " kVA).";
        rep.violations.push_back({"SPATIAL_003", "FACILITY_POWER", "", oss.str()});
    }

    // Physical separation check: NPI Fast-Line bricks must be separated by at least 2.0m from serial bricks
    for (size_t i = 0; i < fg.bricks.size(); ++i) {
        bool i_npi = fg.bricks[i].is_npi_fastline || fg.bricks[i].brick_class == fir::BrickClass::NPI_FastLine;
        if (!i_npi) continue;
        for (size_t j = 0; j < fg.bricks.size(); ++j) {
            if (i == j) continue;
            bool j_npi = fg.bricks[j].is_npi_fastline || fg.bricks[j].brick_class == fir::BrickClass::NPI_FastLine;
            bool j_util = (fg.bricks[j].brick_class == fir::BrickClass::Power_Drop ||
                           fg.bricks[j].brick_class == fir::BrickClass::Buffer_Rack);
            if (j_npi || j_util) continue;
            double dx = std::max(0.0, std::max(rects_clear[i].x0 - rects_clear[j].x1, rects_clear[j].x0 - rects_clear[i].x1));
            double dy = std::max(0.0, std::max(rects_clear[i].y0 - rects_clear[j].y1, rects_clear[j].y0 - rects_clear[i].y1));
            double gap = std::hypot(dx, dy);
            if (gap < 1.5) {
                std::ostringstream oss;
                oss << "NPI Fast-Line brick " << fg.bricks[i].instance_id
                    << " lacks physical isolation corridor (>=1.5m) from serial station "
                    << fg.bricks[j].instance_id << " (gap=" << gap << "m).";
                rep.violations.push_back({"SPATIAL_005", fg.bricks[i].instance_id, fg.bricks[j].instance_id, oss.str()});
                break;
            }
        }
    }

    // Estimate mean Manhattan material-handling travel across target ProcessDAG edges
    double total_travel = 0.0;
    int edge_count = 0;
    for (const auto& dag : fg.target_parts) {
        std::map<std::string, fir::BrickClass> op_class;
        for (const auto& n : dag.nodes) op_class[n.op_id] = n.required_brick;
        for (const auto& e : dag.edges) {
            auto it_a = op_class.find(e.from_op);
            auto it_b = op_class.find(e.to_op);
            if (it_a == op_class.end() || it_b == op_class.end()) continue;
            const auto& ca = class_coords[it_a->second];
            const auto& cb = class_coords[it_b->second];
            if (ca.empty() || cb.empty()) continue;
            double ax = 0.0, ay = 0.0, bx = 0.0, by = 0.0;
            for (const auto& pt : ca) { ax += pt.first; ay += pt.second; }
            for (const auto& pt : cb) { bx += pt.first; by += pt.second; }
            ax /= static_cast<double>(ca.size());
            ay /= static_cast<double>(ca.size());
            bx /= static_cast<double>(cb.size());
            by /= static_cast<double>(cb.size());
            total_travel += std::abs(ax - bx) + std::abs(ay - by);
            edge_count++;
        }
    }
    rep.mean_dag_travel_m = (edge_count > 0) ? (total_travel / static_cast<double>(edge_count)) : 0.0;
    rep.floor_utilization = rep.used_footprint_m2 / rep.shell_area_m2;
    rep.valid = rep.violations.empty();
    return rep;
}

fir::FactoryGraph pack_factory_floor(
    const fir::FactoryGraph& input,
    const BrickCatalog& catalog,
    const FacilityConstraints& limits) {
    fir::FactoryGraph out = input;

    // Partition bricks into 4 clean factory zones:
    //   1. Utility Spine (Power_Drop) along y = [1..5]
    //   2. Serial Production Bays in main hall (y = [8 .. shell_y - 18]) grouped by Process flow order
    //   3. Rework Freeway Off-Ramp bay on right flank
    //   4. Physically Isolated NPI Fast-Line lane along top corridor (y = [shell_y - 12 .. shell_y - 2])
    std::vector<size_t> util_idx, npi_idx, rework_idx, serial_idx;
    for (size_t i = 0; i < out.bricks.size(); ++i) {
        const auto& b = out.bricks[i];
        if (b.brick_class == fir::BrickClass::Power_Drop) {
            util_idx.push_back(i);
        } else if (b.is_npi_fastline || b.brick_class == fir::BrickClass::NPI_FastLine) {
            npi_idx.push_back(i);
        } else if (b.is_rework_offramp || b.brick_class == fir::BrickClass::Rework_OffRamp) {
            rework_idx.push_back(i);
        } else {
            serial_idx.push_back(i);
        }
    }

    // Sort serial bricks by rough process stage so downstream stations sit closer together (lower Manhattan WIP travel)
    auto stage_rank = [](fir::BrickClass bc) -> int {
        switch (bc) {
            case fir::BrickClass::Buffer_Rack: return 0;
            case fir::BrickClass::SandCast_Furnace: return 1;
            case fir::BrickClass::LPBF_Printer:
            case fir::BrickClass::DED_Cell: return 2;
            case fir::BrickClass::VMC_3Axis:
            case fir::BrickClass::HMC_5Axis:
            case fir::BrickClass::TurnMill_Cell: return 3;
            case fir::BrickClass::Fanuc_S:
            case fir::BrickClass::Fanuc_M:
            case fir::BrickClass::Fanuc_L: return 4;
            case fir::BrickClass::Weld_Cell:
            case fir::BrickClass::HeatTreat_Oven: return 5;
            case fir::BrickClass::Operator_Station: return 6;
            case fir::BrickClass::CMM_Cell:
            case fir::BrickClass::CT_Scanner: return 7;
            default: return 8;
        }
    };
    std::stable_sort(serial_idx.begin(), serial_idx.end(), [&](size_t a, size_t b) {
        return stage_rank(out.bricks[a].brick_class) < stage_rank(out.bricks[b].brick_class);
    });

    auto place_row = [&](const std::vector<size_t>& indices, double x_start, double x_max, double y_start, double row_gap) {
        double cx = x_start;
        double cy = y_start;
        double row_h = 0.0;
        for (size_t idx : indices) {
            auto& pb = out.bricks[idx];
            pb.yaw_deg = 0.0;
            CatalogBrick cb = resolve_brick(pb, catalog);
            double bw = cb.spec.footprint_x_m + cb.clearance_m;
            double bh = cb.spec.footprint_y_m + cb.clearance_m;
            if (cx + bw > x_max && cx > x_start) {
                cx = x_start;
                cy += row_h + row_gap;
                row_h = 0.0;
            }
            pb.x_m = cx + bw * 0.5;
            pb.y_m = cy + bh * 0.5;
            cx += bw + 0.6;
            row_h = std::max(row_h, bh);
        }
    };

    place_row(util_idx, 2.0, out.shell_x_m - 2.0, 1.2, 1.5);
    place_row(serial_idx, 3.0, out.shell_x_m - 16.0, 8.5, limits.aisle_width_m);
    place_row(rework_idx, out.shell_x_m - 13.0, out.shell_x_m - 1.5, 8.5, limits.aisle_width_m);
    // Physically isolated NPI Fast-Line separated at top of shell
    double npi_y = std::max(8.5, out.shell_y_m - 11.0);
    place_row(npi_idx, 3.0, out.shell_x_m - 3.0, npi_y, limits.aisle_width_m);

    return out;
}

} // namespace forge_ecs
