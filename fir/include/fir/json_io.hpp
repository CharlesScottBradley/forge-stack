#pragma once

#include "fir/types.hpp"
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>

namespace fir {

using json = nlohmann::json;

inline std::string to_string(UnitSystem u) { return u == UnitSystem::INCH ? "INCH" : "MM"; }
inline UnitSystem unit_from_string(const std::string& s) {
    if (s == "INCH" || s == "IN" || s == "inch") return UnitSystem::INCH;
    return UnitSystem::MM;
}

inline std::string to_string(GdtCharacteristic c) {
    switch (c) {
        case GdtCharacteristic::Straightness: return "Straightness";
        case GdtCharacteristic::Flatness: return "Flatness";
        case GdtCharacteristic::Circularity: return "Circularity";
        case GdtCharacteristic::Cylindricity: return "Cylindricity";
        case GdtCharacteristic::ProfileOfLine: return "ProfileOfLine";
        case GdtCharacteristic::ProfileOfSurface: return "ProfileOfSurface";
        case GdtCharacteristic::Perpendicularity: return "Perpendicularity";
        case GdtCharacteristic::Angularity: return "Angularity";
        case GdtCharacteristic::Parallelism: return "Parallelism";
        case GdtCharacteristic::Position: return "Position";
        case GdtCharacteristic::Concentricity: return "Concentricity";
        case GdtCharacteristic::Symmetry: return "Symmetry";
        case GdtCharacteristic::CircularRunout: return "CircularRunout";
        case GdtCharacteristic::TotalRunout: return "TotalRunout";
        default: return "Unknown";
    }
}

inline GdtCharacteristic gdt_from_string(const std::string& s) {
    if (s == "Straightness") return GdtCharacteristic::Straightness;
    if (s == "Flatness") return GdtCharacteristic::Flatness;
    if (s == "Circularity") return GdtCharacteristic::Circularity;
    if (s == "Cylindricity") return GdtCharacteristic::Cylindricity;
    if (s == "ProfileOfLine") return GdtCharacteristic::ProfileOfLine;
    if (s == "ProfileOfSurface") return GdtCharacteristic::ProfileOfSurface;
    if (s == "Perpendicularity") return GdtCharacteristic::Perpendicularity;
    if (s == "Angularity") return GdtCharacteristic::Angularity;
    if (s == "Parallelism") return GdtCharacteristic::Parallelism;
    if (s == "Position") return GdtCharacteristic::Position;
    if (s == "Concentricity") return GdtCharacteristic::Concentricity;
    if (s == "Symmetry") return GdtCharacteristic::Symmetry;
    if (s == "CircularRunout") return GdtCharacteristic::CircularRunout;
    if (s == "TotalRunout") return GdtCharacteristic::TotalRunout;
    return GdtCharacteristic::Unknown;
}

inline std::string to_string(MaterialCondition m) {
    switch (m) {
        case MaterialCondition::MMC: return "MMC";
        case MaterialCondition::LMC: return "LMC";
        default: return "RFS";
    }
}
inline MaterialCondition mc_from_string(const std::string& s) {
    if (s == "MMC" || s == "M") return MaterialCondition::MMC;
    if (s == "LMC" || s == "L") return MaterialCondition::LMC;
    return MaterialCondition::RFS;
}

inline std::string to_string(FeatureType ft) {
    switch (ft) {
        case FeatureType::Plane: return "Plane";
        case FeatureType::CylinderHole: return "CylinderHole";
        case FeatureType::CylinderBoss: return "CylinderBoss";
        case FeatureType::Slot: return "Slot";
        case FeatureType::Tab: return "Tab";
        case FeatureType::Sphere: return "Sphere";
        case FeatureType::Cone: return "Cone";
        case FeatureType::FreeformSurface: return "FreeformSurface";
        case FeatureType::Axis: return "Axis";
        case FeatureType::CenterPlane: return "CenterPlane";
        case FeatureType::Edge: return "Edge";
        case FeatureType::Thread: return "Thread";
        default: return "Unknown";
    }
}
inline FeatureType feature_from_string(const std::string& s) {
    if (s == "Plane") return FeatureType::Plane;
    if (s == "CylinderHole") return FeatureType::CylinderHole;
    if (s == "CylinderBoss") return FeatureType::CylinderBoss;
    if (s == "Slot") return FeatureType::Slot;
    if (s == "Tab") return FeatureType::Tab;
    if (s == "Sphere") return FeatureType::Sphere;
    if (s == "Cone") return FeatureType::Cone;
    if (s == "FreeformSurface") return FeatureType::FreeformSurface;
    if (s == "Axis") return FeatureType::Axis;
    if (s == "CenterPlane") return FeatureType::CenterPlane;
    if (s == "Edge") return FeatureType::Edge;
    if (s == "Thread") return FeatureType::Thread;
    return FeatureType::Unknown;
}

inline std::string to_string(DimensionType dt) {
    switch (dt) {
        case DimensionType::Linear: return "Linear";
        case DimensionType::Diameter: return "Diameter";
        case DimensionType::Radius: return "Radius";
        case DimensionType::Angle: return "Angle";
        case DimensionType::Depth: return "Depth";
        case DimensionType::ThreadPitch: return "ThreadPitch";
        case DimensionType::Chamfer: return "Chamfer";
        case DimensionType::Counterbore: return "Counterbore";
        case DimensionType::Countersink: return "Countersink";
        case DimensionType::SurfaceFinishRa: return "SurfaceFinishRa";
        default: return "Unknown";
    }
}
inline DimensionType dim_from_string(const std::string& s) {
    if (s == "Linear") return DimensionType::Linear;
    if (s == "Diameter") return DimensionType::Diameter;
    if (s == "Radius") return DimensionType::Radius;
    if (s == "Angle") return DimensionType::Angle;
    if (s == "Depth") return DimensionType::Depth;
    if (s == "ThreadPitch") return DimensionType::ThreadPitch;
    if (s == "Chamfer") return DimensionType::Chamfer;
    if (s == "Counterbore") return DimensionType::Counterbore;
    if (s == "Countersink") return DimensionType::Countersink;
    if (s == "SurfaceFinishRa") return DimensionType::SurfaceFinishRa;
    return DimensionType::Unknown;
}

inline std::string to_string(SlotStatus st) {
    switch (st) {
        case SlotStatus::Verified: return "Verified";
        case SlotStatus::PointerCopied: return "PointerCopied";
        case SlotStatus::Inferred: return "Inferred";
        case SlotStatus::Abstained: return "Abstained";
    }
    return "Verified";
}
inline SlotStatus status_from_string(const std::string& s) {
    if (s == "PointerCopied") return SlotStatus::PointerCopied;
    if (s == "Inferred") return SlotStatus::Inferred;
    if (s == "Abstained") return SlotStatus::Abstained;
    return SlotStatus::Verified;
}

inline std::string to_string(Severity sev) {
    switch (sev) {
        case Severity::Info: return "Info";
        case Severity::Warning: return "Warning";
        case Severity::Error: return "Error";
        case Severity::Critical: return "Critical";
    }
    return "Error";
}

inline std::string to_string(ProcessType pt) {
    switch (pt) {
        case ProcessType::RawStock: return "RawStock";
        case ProcessType::SandCasting: return "SandCasting";
        case ProcessType::InvestmentCasting: return "InvestmentCasting";
        case ProcessType::Forging: return "Forging";
        case ProcessType::Machining3Axis: return "Machining3Axis";
        case ProcessType::Machining5Axis: return "Machining5Axis";
        case ProcessType::TurnMill: return "TurnMill";
        case ProcessType::MetalAM_LPBF: return "MetalAM_LPBF";
        case ProcessType::MetalAM_DED: return "MetalAM_DED";
        case ProcessType::SheetMetal: return "SheetMetal";
        case ProcessType::Welding: return "Welding";
        case ProcessType::HeatTreat: return "HeatTreat";
        case ProcessType::Anodize: return "Anodize";
        case ProcessType::Passivation: return "Passivation";
        case ProcessType::ChromateConversion: return "ChromateConversion";
        case ProcessType::ShotPeen: return "ShotPeen";
        case ProcessType::Plating: return "Plating";
        case ProcessType::NDT_Penetrant: return "NDT_Penetrant";
        case ProcessType::NDT_Radiography: return "NDT_Radiography";
        case ProcessType::NDT_CT: return "NDT_CT";
        case ProcessType::NDT_Ultrasonic: return "NDT_Ultrasonic";
        case ProcessType::CMM_Inspection: return "CMM_Inspection";
        case ProcessType::Assembly: return "Assembly";
        case ProcessType::DeburrWash: return "DeburrWash";
    }
    return "Machining5Axis";
}

inline std::string to_string(BrickClass bc) {
    switch (bc) {
        case BrickClass::VMC_3Axis: return "VMC_3Axis";
        case BrickClass::HMC_5Axis: return "HMC_5Axis";
        case BrickClass::TurnMill_Cell: return "TurnMill_Cell";
        case BrickClass::Fanuc_S: return "Fanuc_S";
        case BrickClass::Fanuc_M: return "Fanuc_M";
        case BrickClass::Fanuc_L: return "Fanuc_L";
        case BrickClass::CMM_Cell: return "CMM_Cell";
        case BrickClass::CT_Scanner: return "CT_Scanner";
        case BrickClass::Weld_Cell: return "Weld_Cell";
        case BrickClass::LPBF_Printer: return "LPBF_Printer";
        case BrickClass::DED_Cell: return "DED_Cell";
        case BrickClass::SandCast_Furnace: return "SandCast_Furnace";
        case BrickClass::HeatTreat_Oven: return "HeatTreat_Oven";
        case BrickClass::Rework_OffRamp: return "Rework_OffRamp";
        case BrickClass::NPI_FastLine: return "NPI_FastLine";
        case BrickClass::Power_Drop: return "Power_Drop";
        case BrickClass::Operator_Station: return "Operator_Station";
        case BrickClass::Buffer_Rack: return "Buffer_Rack";
    }
    return "HMC_5Axis";
}

inline json to_json_bbox(const BBox2D& b) {
    return json{{"page", b.page}, {"x0", b.x0}, {"y0", b.y0}, {"x1", b.x1}, {"y1", b.y1}, {"valid", b.valid}};
}

inline BBox2D bbox_from_json(const json& j) {
    BBox2D b;
    if (!j.is_object()) return b;
    b.page = j.value("page", 1);
    b.x0 = j.value("x0", 0.0);
    b.y0 = j.value("y0", 0.0);
    b.x1 = j.value("x1", 0.0);
    b.y1 = j.value("y1", 0.0);
    b.valid = j.value("valid", false);
    return b;
}

inline PartSpec part_spec_from_json(const json& j) {
    PartSpec p;
    p.part_id = j.value("part_id", "");
    p.revision = j.value("revision", "");
    p.title = j.value("title", "");
    p.material_alloy = j.value("material_alloy", "");
    p.material_family = j.value("material_family", "unknown");
    p.unit_system = unit_from_string(j.value("unit_system", "MM"));
    p.standard_year = j.value("standard_year", "ASME_Y14.5_2018");
    p.mass_kg = j.value("mass_kg", 0.0);
    if (j.contains("bbox_mm") && j["bbox_mm"].is_object()) {
        const auto& bb = j["bbox_mm"];
        p.bbox_mm.dx_mm = bb.value("dx_mm", 0.0);
        p.bbox_mm.dy_mm = bb.value("dy_mm", 0.0);
        p.bbox_mm.dz_mm = bb.value("dz_mm", 0.0);
        p.bbox_mm.volume_mm3 = bb.value("volume_mm3", 0.0);
        p.bbox_mm.surface_area_mm2 = bb.value("surface_area_mm2", 0.0);
        p.bbox_mm.valid = bb.value("valid", false);
    }
    if (j.contains("defined_datums") && j["defined_datums"].is_array()) {
        for (const auto& d : j["defined_datums"]) p.defined_datums.push_back(d.get<std::string>());
    }
    if (j.contains("dimensions") && j["dimensions"].is_array()) {
        for (const auto& dj : j["dimensions"]) {
            DimensionCallout dc;
            dc.id = dj.value("id", "");
            dc.dim_type = dim_from_string(dj.value("dim_type", "Linear"));
            dc.nominal = dj.value("nominal", 0.0);
            dc.tol_plus = dj.value("tol_plus", 0.0);
            dc.tol_minus = dj.value("tol_minus", 0.0);
            dc.unit = unit_from_string(dj.value("unit", to_string(p.unit_system)));
            dc.quantity = dj.value("quantity", 1);
            dc.is_basic = dj.value("is_basic", false);
            dc.is_reference = dj.value("is_reference", false);
            dc.target_feature_type = feature_from_string(dj.value("target_feature_type", "Unknown"));
            dc.source_text = dj.value("source_text", "");
            dc.confidence = dj.value("confidence", 1.0);
            dc.status = status_from_string(dj.value("status", "Verified"));
            if (dj.contains("crop")) dc.crop = bbox_from_json(dj["crop"]);
            p.dimensions.push_back(std::move(dc));
        }
    }
    if (j.contains("dimension_chains") && j["dimension_chains"].is_array()) {
        for (const auto& cj : j["dimension_chains"]) {
            DimensionChain ch;
            ch.id = cj.value("id", "");
            ch.closing_dim_id = cj.value("closing_dim_id", "");
            if (cj.contains("members") && cj["members"].is_array()) {
                for (const auto& mj : cj["members"]) {
                    ChainMember cm;
                    cm.dim_id = mj.value("dim_id", "");
                    cm.sign = mj.value("sign", 1);
                    ch.members.push_back(std::move(cm));
                }
            }
            p.dimension_chains.push_back(std::move(ch));
        }
    }
    if (j.contains("gdt_frames") && j["gdt_frames"].is_array()) {
        for (const auto& gj : j["gdt_frames"]) {
            GdtFrame gf;
            gf.id = gj.value("id", "");
            gf.characteristic = gdt_from_string(gj.value("characteristic", "Unknown"));
            gf.tolerance_val = gj.value("tolerance_val", 0.0);
            gf.unit = unit_from_string(gj.value("unit", to_string(p.unit_system)));
            gf.diameter_zone = gj.value("diameter_zone", false);
            gf.material_condition = mc_from_string(gj.value("material_condition", "RFS"));
            if (gj.contains("datums") && gj["datums"].is_array()) {
                for (const auto& dr : gj["datums"]) {
                    DatumRef d;
                    d.label = dr.value("label", "");
                    d.modifier = mc_from_string(dr.value("modifier", "RFS"));
                    gf.datums.push_back(std::move(d));
                }
            }
            gf.target_feature_type = feature_from_string(gj.value("target_feature_type", "Unknown"));
            gf.target_feature_id = gj.value("target_feature_id", "");
            gf.is_composite = gj.value("is_composite", false);
            gf.lower_tier_tolerance = gj.value("lower_tier_tolerance", 0.0);
            if (gj.contains("lower_tier_datums") && gj["lower_tier_datums"].is_array()) {
                for (const auto& dr : gj["lower_tier_datums"]) {
                    DatumRef d;
                    d.label = dr.value("label", "");
                    d.modifier = mc_from_string(dr.value("modifier", "RFS"));
                    gf.lower_tier_datums.push_back(std::move(d));
                }
            }
            gf.source_text = gj.value("source_text", "");
            gf.confidence = gj.value("confidence", 1.0);
            gf.status = status_from_string(gj.value("status", "Verified"));
            if (gj.contains("crop")) gf.crop = bbox_from_json(gj["crop"]);
            p.gdt_frames.push_back(std::move(gf));
        }
    }
    if (j.contains("mil_specs") && j["mil_specs"].is_array()) {
        for (const auto& mj : j["mil_specs"]) {
            MilSpecCallout ms;
            ms.id = mj.value("id", "");
            ms.raw_code = mj.value("raw_code", "");
            ms.canonical_code = mj.value("canonical_code", "");
            ms.spec_class = mj.value("spec_class", "");
            ms.type_or_grade = mj.value("type_or_grade", "");
            ms.source_text = mj.value("source_text", "");
            ms.confidence = mj.value("confidence", 1.0);
            ms.status = status_from_string(mj.value("status", "Verified"));
            if (mj.contains("crop")) ms.crop = bbox_from_json(mj["crop"]);
            p.mil_specs.push_back(std::move(ms));
        }
    }
    if (j.contains("notes") && j["notes"].is_array()) {
        for (const auto& n : j["notes"]) p.notes.push_back(n.get<std::string>());
    }
    if (j.contains("m_states") && j["m_states"].is_array()) {
        for (const auto& m : j["m_states"]) p.m_states.push_back(m.get<std::string>());
    }
    return p;
}

inline json verify_report_to_json(const VerifyReport& r) {
    json diags = json::array();
    for (const auto& d : r.diagnostics) {
        diags.push_back(json{
            {"code", d.code},
            {"rule_id", d.rule_id},
            {"category", d.category},
            {"severity", to_string(d.severity)},
            {"message", d.message},
            {"evidence", d.evidence},
            {"suggested_fix", d.suggested_fix},
            {"field_path", d.field_path},
            {"crop", to_json_bbox(d.crop)}
        });
    }
    json pnodes = json::array();
    for (const auto& n : r.process_dag.nodes) {
        pnodes.push_back(json{
            {"op_id", n.op_id},
            {"sequence", n.sequence},
            {"process_type", to_string(n.process_type)},
            {"required_brick", to_string(n.required_brick)},
            {"tightest_tol_mm", n.tightest_tol_mm},
            {"est_cycle_time_min", n.est_cycle_time_min},
            {"est_setup_time_min", n.est_setup_time_min},
            {"nadcap_required", n.nadcap_required},
            {"governing_spec", n.governing_spec},
            {"notes", n.notes}
        });
    }
    json pedges = json::array();
    for (const auto& e : r.process_dag.edges) {
        pedges.push_back(json{{"from_op", e.from_op}, {"to_op", e.to_op}});
    }
    return json{
        {"part_id", r.part_id},
        {"passed", r.passed},
        {"y145_violations", r.y145_violations},
        {"step_drifts", r.step_drifts},
        {"spec_violations", r.spec_violations},
        {"skill_tree_violations", r.skill_tree_violations},
        {"abstained_slots", r.abstained_slots},
        {"verify_ms", r.verify_ms},
        {"diagnostics", diags},
        {"process_dag", {{"part_id", r.process_dag.part_id}, {"nodes", pnodes}, {"edges", pedges}}}
    };
}

} // namespace fir
