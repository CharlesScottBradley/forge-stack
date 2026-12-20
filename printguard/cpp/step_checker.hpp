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
    int bound_face_count = 0;                   // Count of concrete B-Rep TopoDS_Face entities bound via OCCT XDE
    std::vector<std::string> bound_face_types;  // e.g., "Plane", "Cylinder", "Freeform"
};

struct StepPmiSummary {
    std::string schema_name; // e.g., AP203, AP214, AP242
    bool unit_is_inch = false;
    bool xde_parsed = false;
    int xde_bound_gdt_count = 0;
    int xde_bound_face_count = 0;
    int geometric_tolerance_entities = 0;
    int datum_feature_entities = 0;
    int dimensional_size_entities = 0;
    std::vector<std::string> embedded_datum_labels;
    std::vector<StepSemanticGdt> semantic_gdt;
};

struct StepAssemblyComponent {
    std::string name;
    int occurrence_count = 0;
};

struct StepInterference {
    int solid_a = -1;
    int solid_b = -1;
    double volume_mm3 = 0.0;
};

struct StepAssemblySummary {
    bool is_assembly = false;
    std::string root_product;
    int nauo_edges = 0;
    int total_leaf_instances = 0;
    std::vector<StepAssemblyComponent> leaf_components;
    std::vector<StepInterference> interferences;
};

struct StepNurbsSummary {
    int nurbs_face_count = 0;
    int freeform_analytic_face_count = 0; // revolution, extrusion, torus, sphere, cone
    int degenerate_nurbs_faces = 0;
    double freeform_surface_area_mm2 = 0.0;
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
    StepAssemblySummary assembly;
    StepNurbsSummary nurbs;
    double parse_ms = 0.0;
    std::string error;
};

class StepChecker {
public:
    StepGeometrySummary inspect_step(const std::string& step_path) const;

    // Cross-check extracted 2D PartSpec dimensions/features/BOM/threads against 3D STEP B-Rep & PMI:
    //   STEP_001: Overall bounding envelope check
    //   STEP_002: Cylindrical diameter match (holes & bosses)
    //   STEP_003: Cylindrical pattern hole-count verification
    //   STEP_004: Parallel planar face-to-face linear distance verification
    //   STEP_005: Cylindrical blend / fillet radius verification
    //   STEP_006: Hole/pocket depth verification
    //   STEP_007: Thread tap-drill / minor-diameter & thread depth verification (ASME B1.1 / ISO 261)
    //   STEP_008: Freeform NURBS / B-Spline surface integrity & ProfileOfSurface verification
    //   PMI_001..003: 3-way AP242 semantic PMI cross-verification
    //   ASM_001..003: Multi-part STEP assembly NAUO BOM reconciliation & solid interference
    std::vector<fir::VerifyDiagnostic> verify_against_step(
        const fir::PartSpec& part,
        const StepGeometrySummary& geom,
        double geometric_eps_mm = 0.06) const;
};

} // namespace printguard
