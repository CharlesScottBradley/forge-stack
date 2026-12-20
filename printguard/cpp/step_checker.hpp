#pragma once

#include "fir/types.hpp"
#include <map>
#include <string>
#include <vector>

namespace printguard {

struct StepCylinderFeature {
    double diameter_mm = 0.0;
    double depth_mm = 0.0;
    bool is_hole = true;
    double axis_x = 0.0;
    double axis_y = 0.0;
    double axis_z = 0.0;
    double origin_x = 0.0;
    double origin_y = 0.0;
    double origin_z = 0.0;
    int face_count = 1;
};

struct StepPlanarDistance {
    double distance_mm = 0.0;
    double nx = 0.0;
    double ny = 0.0;
    double nz = 0.0;
};

struct StepSemanticGdt {
    std::string name;
    fir::GdtCharacteristic characteristic = fir::GdtCharacteristic::Unknown;
    double tolerance_mm = 0.0;
    fir::MaterialCondition material_condition = fir::MaterialCondition::RFS;
    std::vector<std::string> datums;
};

struct StepPmiSummary {
    std::string schema_name; // e.g., AP203, AP214, AP242
    bool unit_is_inch = false;
    int geometric_tolerance_entities = 0;
    int datum_feature_entities = 0;
    int dimensional_size_entities = 0;
    std::vector<std::string> embedded_datum_labels;
    std::vector<StepSemanticGdt> semantic_gdt;
};

struct StepGeometrySummary {
    bool loaded = false;
    std::string step_path;
    fir::BoundingBox3D bbox_mm;
    int solid_count = 0;
    int face_count = 0;
    int planar_face_count = 0;
    std::vector<StepCylinderFeature> cylinders;
    std::vector<double> fillet_radii_mm;
    std::vector<StepPlanarDistance> planar_distances;
    StepPmiSummary pmi;
    double parse_ms = 0.0;
    std::string error;
};

class StepChecker {
public:
    StepGeometrySummary inspect_step(const std::string& step_path) const;

    // Cross-check extracted 2D PartSpec dimensions/features against 3D STEP B-Rep:
    //   STEP_001: Overall bounding envelope check
    //   STEP_002: Cylindrical diameter match (holes & bosses)
    //   STEP_003: Cylindrical pattern hole-count verification
    //   STEP_004: Parallel planar face-to-face linear distance verification
    //   STEP_005: Cylindrical blend / fillet radius verification
    //   STEP_006: Hole/pocket depth verification
    std::vector<fir::VerifyDiagnostic> verify_against_step(
        const fir::PartSpec& part,
        const StepGeometrySummary& geom,
        double geometric_eps_mm = 0.06) const;
};

} // namespace printguard
