#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace fir {

enum class UnitSystem : uint8_t {
    MM = 0,
    INCH = 1
};

enum class GdtCharacteristic : uint8_t {
    Straightness = 0,
    Flatness,
    Circularity,
    Cylindricity,
    ProfileOfLine,
    ProfileOfSurface,
    Perpendicularity,
    Angularity,
    Parallelism,
    Position,
    Concentricity,
    Symmetry,
    CircularRunout,
    TotalRunout,
    Unknown
};

enum class MaterialCondition : uint8_t {
    RFS = 0,
    MMC,
    LMC
};

enum class FeatureType : uint8_t {
    Plane = 0,
    CylinderHole,
    CylinderBoss,
    Slot,
    Tab,
    Sphere,
    Cone,
    FreeformSurface,
    Axis,
    CenterPlane,
    Edge,
    Thread,
    Unknown
};

enum class DimensionType : uint8_t {
    Linear = 0,
    Diameter,
    Radius,
    Angle,
    Depth,
    ThreadPitch,
    Chamfer,
    Counterbore,
    Countersink,
    SurfaceFinishRa,
    Unknown
};

enum class ProcessType : uint8_t {
    RawStock = 0,
    SandCasting,
    InvestmentCasting,
    Forging,
    Machining3Axis,
    Machining5Axis,
    TurnMill,
    MetalAM_LPBF,
    MetalAM_DED,
    SheetMetal,
    Welding,
    HeatTreat,
    Anodize,
    Passivation,
    ChromateConversion,
    ShotPeen,
    Plating,
    NDT_Penetrant,
    NDT_Radiography,
    NDT_CT,
    NDT_Ultrasonic,
    CMM_Inspection,
    Assembly,
    DeburrWash
};

enum class BrickClass : uint8_t {
    VMC_3Axis = 0,
    HMC_5Axis,
    TurnMill_Cell,
    Fanuc_S,
    Fanuc_M,
    Fanuc_L,
    CMM_Cell,
    CT_Scanner,
    Weld_Cell,
    LPBF_Printer,
    DED_Cell,
    SandCast_Furnace,
    HeatTreat_Oven,
    Rework_OffRamp,
    NPI_FastLine,
    Power_Drop,
    Operator_Station,
    Buffer_Rack
};

enum class SlotStatus : uint8_t {
    Verified = 0,
    PointerCopied,
    Inferred,
    Abstained
};

enum class Severity : uint8_t {
    Info = 0,
    Warning,
    Error,
    Critical
};

struct BBox2D {
    int page = 1;
    double x0 = 0.0;
    double y0 = 0.0;
    double x1 = 0.0;
    double y1 = 0.0;
    bool valid = false;
};

struct DatumRef {
    std::string label;
    MaterialCondition modifier = MaterialCondition::RFS;
};

struct GdtFrame {
    std::string id;
    GdtCharacteristic characteristic = GdtCharacteristic::Unknown;
    double tolerance_val = 0.0;
    UnitSystem unit = UnitSystem::MM;
    bool diameter_zone = false;
    MaterialCondition material_condition = MaterialCondition::RFS;
    std::vector<DatumRef> datums;
    FeatureType target_feature_type = FeatureType::Unknown;
    std::string target_feature_id;
    bool is_composite = false;
    double lower_tier_tolerance = 0.0;
    std::vector<DatumRef> lower_tier_datums;
    std::string source_text;
    double confidence = 1.0;
    SlotStatus status = SlotStatus::Verified;
    BBox2D crop;
};

struct DimensionCallout {
    std::string id;
    DimensionType dim_type = DimensionType::Linear;
    double nominal = 0.0;
    double tol_plus = 0.0;
    double tol_minus = 0.0;
    UnitSystem unit = UnitSystem::MM;
    int quantity = 1;
    bool is_basic = false;
    bool is_reference = false;
    FeatureType target_feature_type = FeatureType::Unknown;
    std::string source_text;
    double confidence = 1.0;
    SlotStatus status = SlotStatus::Verified;
    BBox2D crop;
};

struct MilSpecCallout {
    std::string id;
    std::string raw_code;
    std::string canonical_code;
    std::string spec_class;
    std::string type_or_grade;
    std::string source_text;
    double confidence = 1.0;
    SlotStatus status = SlotStatus::Verified;
    BBox2D crop;
};

struct BoundingBox3D {
    double dx_mm = 0.0;
    double dy_mm = 0.0;
    double dz_mm = 0.0;
    double volume_mm3 = 0.0;
    double surface_area_mm2 = 0.0;
    bool valid = false;
};

struct ChainMember {
    std::string dim_id;
    int sign = 1; // +1 or -1
};

struct DimensionChain {
    std::string id;
    std::vector<ChainMember> members;
    std::string closing_dim_id;
};

struct WeldCallout {
    std::string id;
    std::string weld_type;      // Fillet, Groove, Butt, Plug, Spot, Flare
    std::string process;        // GTAW, GMAW, EBW, LBW, FSW, Unknown
    double size_mm = 0.0;
    bool all_around = false;
    bool field_weld = false;
    std::string filler_alloy;   // e.g. ER4043, ER308L, ERTi-5
    std::string governing_spec; // e.g. AWS D17.1, NAVSEA S9074
    std::string source_text;
    double confidence = 1.0;
    SlotStatus status = SlotStatus::Verified;
    BBox2D crop;
};

struct BomItem {
    int find_no = 0;
    std::string part_number;
    std::string cage_code;
    std::string nomenclature;
    std::string material;
    int quantity = 1;
    std::string source_text;
    double confidence = 1.0;
    SlotStatus status = SlotStatus::Verified;
    BBox2D crop;
};

struct ThreadCallout {
    std::string id;
    std::string designation; // e.g. "1/4-20 UNC", "M6x1.0", "#10-32 UNF"
    bool is_internal = true;
    double depth_mm = 0.0;   // 0.0 = through / unspecified
    int quantity = 1;
    std::string thread_class; // e.g. "2B", "3B", "6H"
    std::string source_text;
    double confidence = 1.0;
    SlotStatus status = SlotStatus::Verified;
    BBox2D crop;
};

struct PartSpec {
    std::string part_id;
    std::string revision;
    std::string title;
    std::string material_alloy;
    std::string material_family; // aluminum, stainless, titanium, steel, nickel, copper, polymer
    UnitSystem unit_system = UnitSystem::MM;
    std::string standard_year = "ASME_Y14.5_2018";
    BoundingBox3D bbox_mm;
    double mass_kg = 0.0;
    std::vector<std::string> defined_datums;
    std::vector<DimensionCallout> dimensions;
    std::vector<DimensionChain> dimension_chains;
    std::vector<GdtFrame> gdt_frames;
    std::vector<MilSpecCallout> mil_specs;
    std::vector<WeldCallout> weld_callouts;
    std::vector<BomItem> bom_items;
    std::vector<ThreadCallout> thread_callouts;
    std::vector<std::string> notes;
    std::vector<std::string> m_states;
};

struct ProcessNode {
    std::string op_id;
    int sequence = 0;
    ProcessType process_type = ProcessType::Machining5Axis;
    BrickClass required_brick = BrickClass::HMC_5Axis;
    double tightest_tol_mm = 0.05;
    double est_cycle_time_min = 0.0;
    double est_setup_time_min = 0.0;
    bool nadcap_required = false;
    std::string governing_spec;
    std::string notes;
};

struct ProcessEdge {
    std::string from_op;
    std::string to_op;
};

struct ProcessDAG {
    std::string part_id;
    std::vector<ProcessNode> nodes;
    std::vector<ProcessEdge> edges;
};

struct VerifyDiagnostic {
    std::string code;
    std::string rule_id;
    std::string category; // y145, step_drift, assist_spec, abstention, skill_tree
    Severity severity = Severity::Error;
    std::string message;
    std::string evidence;
    std::string suggested_fix;
    std::string field_path;
    BBox2D crop;
};

struct VerifyReport {
    std::string part_id;
    bool passed = true;
    int y145_violations = 0;
    int step_drifts = 0;
    int pmi_drifts = 0;
    int assembly_violations = 0;
    int thread_violations = 0;
    int nurbs_violations = 0;
    int spec_violations = 0;
    int weld_violations = 0;
    int bom_violations = 0;
    int shop_violations = 0;
    int skill_tree_violations = 0;
    int abstained_slots = 0;
    double verify_ms = 0.0;
    std::vector<VerifyDiagnostic> diagnostics;
    ProcessDAG process_dag;
};

// Path 2 (ForgeECS) shared structures locked in F-IR from Day 1
struct BrickSpec {
    std::string sku;
    BrickClass brick_class = BrickClass::HMC_5Axis;
    double footprint_x_m = 0.0;
    double footprint_y_m = 0.0;
    double power_kva = 0.0;
    double capex_usd = 0.0;
    double lead_time_weeks_mean = 0.0;
    double mtbf_hours = 0.0;
    double mttr_hours = 0.0;
    double hourly_opex_usd = 0.0;
};

struct PlacedBrick {
    std::string instance_id;
    std::string sku;
    BrickClass brick_class = BrickClass::HMC_5Axis;
    double x_m = 0.0;
    double y_m = 0.0;
    double yaw_deg = 0.0;
    bool is_npi_fastline = false;
    bool is_rework_offramp = false;
};

struct FactoryGraph {
    std::string factory_id;
    double shell_x_m = 100.0;
    double shell_y_m = 100.0;
    std::vector<PlacedBrick> bricks;
    std::vector<ProcessDAG> target_parts;
};

inline double to_mm(double val, UnitSystem u) {
    return (u == UnitSystem::INCH) ? (val * 25.4) : val;
}

inline bool is_form_characteristic(GdtCharacteristic c) {
    return c == GdtCharacteristic::Straightness ||
           c == GdtCharacteristic::Flatness ||
           c == GdtCharacteristic::Circularity ||
           c == GdtCharacteristic::Cylindricity;
}

inline bool is_orientation_characteristic(GdtCharacteristic c) {
    return c == GdtCharacteristic::Perpendicularity ||
           c == GdtCharacteristic::Angularity ||
           c == GdtCharacteristic::Parallelism;
}

inline bool is_runout_characteristic(GdtCharacteristic c) {
    return c == GdtCharacteristic::CircularRunout ||
           c == GdtCharacteristic::TotalRunout;
}

inline bool is_location_characteristic(GdtCharacteristic c) {
    return c == GdtCharacteristic::Position ||
           c == GdtCharacteristic::Concentricity ||
           c == GdtCharacteristic::Symmetry;
}

inline bool is_feature_of_size(FeatureType ft) {
    return ft == FeatureType::CylinderHole ||
           ft == FeatureType::CylinderBoss ||
           ft == FeatureType::Slot ||
           ft == FeatureType::Tab ||
           ft == FeatureType::Sphere ||
           ft == FeatureType::Thread;
}

} // namespace fir
