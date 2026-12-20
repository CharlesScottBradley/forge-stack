#include "step_checker.hpp"

#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepGProp.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <Message.hxx>
#include <STEPControl_Reader.hxx>
#include <TopAbs_Orientation.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Dir.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <regex>
#include <set>
#include <unordered_map>
#include <sstream>

namespace printguard {

namespace {

std::string fmt3(double v) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(3) << v;
    return oss.str();
}

double point_to_axis_dist(const gp_Pnt& p, const gp_Pnt& orig, const gp_Dir& dir) {
    double vx = p.X() - orig.X();
    double vy = p.Y() - orig.Y();
    double vz = p.Z() - orig.Z();
    double dot = vx * dir.X() + vy * dir.Y() + vz * dir.Z();
    double px = vx - dot * dir.X();
    double py = vy - dot * dir.Y();
    double pz = vz - dot * dir.Z();
    return std::sqrt(px * px + py * py + pz * pz);
}

bool are_coaxial_same_cyl(const StepCylinderFeature& a, const StepCylinderFeature& b) {
    if (std::abs(a.diameter_mm - b.diameter_mm) > 0.02) return false;
    if (a.is_hole != b.is_hole) return false;
    double dot = std::abs(a.axis_x * b.axis_x + a.axis_y * b.axis_y + a.axis_z * b.axis_z);
    if (dot < 0.999) return false;
    gp_Pnt pa(a.origin_x, a.origin_y, a.origin_z);
    gp_Pnt pb(b.origin_x, b.origin_y, b.origin_z);
    gp_Dir da(a.axis_x, a.axis_y, a.axis_z);
    if (point_to_axis_dist(pb, pa, da) > 0.05) return false;
    return true;
}

// Canonicalize a unit normal so antiparallel normals map to the same direction bucket
gp_Dir canonical_normal(const gp_Dir& n) {
    double x = n.X(), y = n.Y(), z = n.Z();
    if (x < -1e-4 || (std::abs(x) <= 1e-4 && y < -1e-4) ||
        (std::abs(x) <= 1e-4 && std::abs(y) <= 1e-4 && z < -1e-4)) {
        return gp_Dir(-x, -y, -z);
    }
    return gp_Dir(x, y, z);
}

fir::GdtCharacteristic characteristic_from_ap242_stmt(const std::string& stmt) {
    if (stmt.find("POSITION_TOLERANCE") != std::string::npos) return fir::GdtCharacteristic::Position;
    if (stmt.find("FLATNESS_TOLERANCE") != std::string::npos) return fir::GdtCharacteristic::Flatness;
    if (stmt.find("STRAIGHTNESS_TOLERANCE") != std::string::npos) return fir::GdtCharacteristic::Straightness;
    if (stmt.find("ROUNDNESS_TOLERANCE") != std::string::npos) return fir::GdtCharacteristic::Circularity;
    if (stmt.find("CYLINDRICITY_TOLERANCE") != std::string::npos) return fir::GdtCharacteristic::Cylindricity;
    if (stmt.find("PERPENDICULARITY_TOLERANCE") != std::string::npos) return fir::GdtCharacteristic::Perpendicularity;
    if (stmt.find("PARALLELISM_TOLERANCE") != std::string::npos) return fir::GdtCharacteristic::Parallelism;
    if (stmt.find("ANGULARITY_TOLERANCE") != std::string::npos) return fir::GdtCharacteristic::Angularity;
    if (stmt.find("SURFACE_PROFILE_TOLERANCE") != std::string::npos) return fir::GdtCharacteristic::ProfileOfSurface;
    if (stmt.find("LINE_PROFILE_TOLERANCE") != std::string::npos) return fir::GdtCharacteristic::ProfileOfLine;
    if (stmt.find("CIRCULAR_RUNOUT_TOLERANCE") != std::string::npos) return fir::GdtCharacteristic::CircularRunout;
    if (stmt.find("TOTAL_RUNOUT_TOLERANCE") != std::string::npos) return fir::GdtCharacteristic::TotalRunout;
    if (stmt.find("CONCENTRICITY_TOLERANCE") != std::string::npos) return fir::GdtCharacteristic::Concentricity;
    if (stmt.find("SYMMETRY_TOLERANCE") != std::string::npos) return fir::GdtCharacteristic::Symmetry;
    return fir::GdtCharacteristic::Unknown;
}

std::vector<int> extract_ref_ids(const std::string& s) {
    std::vector<int> out;
    size_t i = 0;
    while (i < s.size()) {
        if (s[i] == '#') {
            size_t j = i + 1;
            while (j < s.size() && std::isdigit(static_cast<unsigned char>(s[j]))) ++j;
            if (j > i + 1) {
                try {
                    out.push_back(std::stoi(s.substr(i + 1, j - (i + 1))));
                } catch (...) {}
            }
            i = j;
        } else {
            ++i;
        }
    }
    return out;
}

StepPmiSummary parse_step_pmi_metadata(const std::string& step_path) {
    StepPmiSummary pmi;
    std::ifstream ifs(step_path);
    if (!ifs.is_open()) return pmi;

    // Fast single-pass ISO-10303-21 Part-21 statement reader (handles multi-line complex entities)
    std::unordered_map<int, std::string> entities;
    entities.reserve(4096);

    std::string raw((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    if (raw.find("AP242") != std::string::npos) pmi.schema_name = "AP242";
    else if (raw.find("AUTOMOTIVE_DESIGN") != std::string::npos) pmi.schema_name = "AP214";
    else if (raw.find("CONFIG_CONTROL_DESIGN") != std::string::npos) pmi.schema_name = "AP203";
    else pmi.schema_name = "STEP_OTHER";

    if (raw.find("CONVERSION_BASED_UNIT('INCH'") != std::string::npos ||
        raw.find("CONVERSION_BASED_UNIT ( 'INCH'") != std::string::npos ||
        raw.find("'inch'") != std::string::npos) {
        pmi.unit_is_inch = true;
    }

    size_t pos = 0;
    while (pos < raw.size()) {
        size_t semi = raw.find(';', pos);
        if (semi == std::string::npos) break;
        std::string stmt = raw.substr(pos, semi - pos);
        pos = semi + 1;

        size_t hash = stmt.find('#');
        size_t eq = stmt.find('=', hash == std::string::npos ? 0 : hash);
        if (hash == std::string::npos || eq == std::string::npos || eq <= hash + 1) continue;

        bool all_digits = true;
        std::string id_str;
        for (size_t k = hash + 1; k < eq; ++k) {
            if (std::isspace(static_cast<unsigned char>(stmt[k]))) continue;
            if (!std::isdigit(static_cast<unsigned char>(stmt[k]))) { all_digits = false; break; }
            id_str.push_back(stmt[k]);
        }
        if (!all_digits || id_str.empty()) continue;

        int id = 0;
        try { id = std::stoi(id_str); } catch (...) { continue; }
        std::string body = stmt.substr(eq + 1);
        // Only store PMI-relevant entities to keep memory and parse time tiny (<5ms even on 6MB STEP)
        if (body.find("TOLERANCE") != std::string::npos ||
            body.find("DATUM") != std::string::npos ||
            body.find("DIMENSIONAL_SIZE") != std::string::npos ||
            body.find("DIMENSIONAL_LOCATION") != std::string::npos ||
            body.find("LENGTH_MEASURE") != std::string::npos) {
            entities[id] = std::move(body);
        }
    }

    // Pass 1: Resolve DATUM(id -> label), LENGTH_MEASURE(id -> value), DATUM_REFERENCE_COMPARTMENT, DATUM_SYSTEM
    std::unordered_map<int, std::string> datum_by_id;
    std::unordered_map<int, double> measure_by_id;
    std::unordered_map<int, int> comp_to_datum;
    std::unordered_map<int, std::vector<int>> dsys_to_comps;
    std::set<std::string> dlabels;

    std::regex re_datum_entity(R"(DATUM\s*\([^;]*,'([A-Z]{1,2})'\s*\))");
    std::regex re_datum_feat_lbl(R"(DATUM_FEATURE\s*\(\s*'([A-Z]{1,2})')");
    std::regex re_len_meas(R"((?:POSITIVE_)?LENGTH_MEASURE\s*\(\s*([-+]?\d*\.?\d+(?:[eE][-+]?\d+)?)\s*\))");

    for (const auto& [id, body] : entities) {
        if (body.find("DIMENSIONAL_SIZE") != std::string::npos ||
            body.find("DIMENSIONAL_LOCATION") != std::string::npos) {
            pmi.dimensional_size_entities++;
        }
        if (body.find("DATUM_FEATURE(") != std::string::npos) {
            pmi.datum_feature_entities++;
            std::smatch m;
            if (std::regex_search(body, m, re_datum_feat_lbl)) {
                dlabels.insert(m[1].str());
            }
        }
        if (body.find("DATUM(") != std::string::npos &&
            body.find("DATUM_FEATURE") == std::string::npos &&
            body.find("DATUM_SYSTEM") == std::string::npos &&
            body.find("DATUM_REFERENCE") == std::string::npos &&
            body.find("DATUM_TARGET") == std::string::npos) {
            std::smatch m;
            if (std::regex_search(body, m, re_datum_entity)) {
                datum_by_id[id] = m[1].str();
                dlabels.insert(m[1].str());
            }
        }
        if (body.find("LENGTH_MEASURE(") != std::string::npos) {
            std::smatch m;
            if (std::regex_search(body, m, re_len_meas)) {
                try {
                    double v = std::stod(m[1].str());
                    measure_by_id[id] = pmi.unit_is_inch ? (v * 25.4) : v;
                } catch (...) {}
            }
        }
        if (body.find("DATUM_REFERENCE_COMPARTMENT(") != std::string::npos) {
            auto refs = extract_ref_ids(body);
            // Typically (..., #shape_aspect, .F., #datum_id, ...) -> last datum ref or second ref
            for (int r : refs) {
                if (entities.count(r) && entities[r].find("DATUM(") != std::string::npos &&
                    entities[r].find("DATUM_FEATURE") == std::string::npos) {
                    comp_to_datum[id] = r;
                    break;
                }
            }
        }
        if (body.find("DATUM_SYSTEM(") != std::string::npos) {
            size_t lp = body.find(",(");
            if (lp == std::string::npos) lp = body.find(", (");
            if (lp != std::string::npos) {
                size_t rp = body.find(')', lp);
                if (rp != std::string::npos) {
                    dsys_to_comps[id] = extract_ref_ids(body.substr(lp, rp - lp + 1));
                }
            }
        }
    }

    auto resolve_datum_system = [&](int dsys_id) -> std::vector<std::string> {
        std::vector<std::string> out;
        auto it = dsys_to_comps.find(dsys_id);
        if (it == dsys_to_comps.end()) {
            // Direct datum reference fallback
            auto dit = datum_by_id.find(dsys_id);
            if (dit != datum_by_id.end()) out.push_back(dit->second);
            return out;
        }
        for (int comp_id : it->second) {
            auto cit = comp_to_datum.find(comp_id);
            if (cit != comp_to_datum.end()) {
                auto dit = datum_by_id.find(cit->second);
                if (dit != datum_by_id.end()) out.push_back(dit->second);
            } else if (datum_by_id.count(comp_id)) {
                out.push_back(datum_by_id[comp_id]);
            }
        }
        return out;
    };

    // Pass 2: Extract full semantic GD&T frames
    std::regex re_name(R"('([^']*)')");
    for (const auto& [id, body] : entities) {
        fir::GdtCharacteristic ch = characteristic_from_ap242_stmt(body);
        if (ch == fir::GdtCharacteristic::Unknown) continue;
        // Skip tolerance_zone / plus_minus entities
        if (body.find("PLUS_MINUS_TOLERANCE") != std::string::npos) continue;

        pmi.geometric_tolerance_entities++;
        StepSemanticGdt sg;
        sg.characteristic = ch;
        std::smatch nm;
        if (std::regex_search(body, nm, re_name)) sg.name = nm[1].str();

        if (body.find("MAXIMUM_MATERIAL_REQUIREMENT") != std::string::npos) {
            sg.material_condition = fir::MaterialCondition::MMC;
        } else if (body.find("LEAST_MATERIAL_REQUIREMENT") != std::string::npos) {
            sg.material_condition = fir::MaterialCondition::LMC;
        }

        auto refs = extract_ref_ids(body);
        for (int r : refs) {
            if (sg.tolerance_mm <= 0.0 && measure_by_id.count(r)) {
                sg.tolerance_mm = measure_by_id[r];
            }
            if (dsys_to_comps.count(r)) {
                auto ds = resolve_datum_system(r);
                if (!ds.empty()) sg.datums = std::move(ds);
            }
        }
        if (sg.tolerance_mm > 0.0) {
            pmi.semantic_gdt.push_back(std::move(sg));
        }
    }

    pmi.embedded_datum_labels.assign(dlabels.begin(), dlabels.end());
    return pmi;
}

} // namespace

StepGeometrySummary StepChecker::inspect_step(const std::string& step_path) const {
    auto t0 = std::chrono::steady_clock::now();
    StepGeometrySummary out;
    out.step_path = step_path;
    out.pmi = parse_step_pmi_metadata(step_path);

    // Suppress stray OCCT diagnostic text on stdout so CLI always emits clean JSON
    Message::DefaultMessenger()->RemovePrinters(STANDARD_TYPE(Message_Printer));

    STEPControl_Reader reader;
    IFSelect_ReturnStatus status = reader.ReadFile(step_path.c_str());
    if (status != IFSelect_RetDone) {
        out.error = "Failed to read STEP file: " + step_path;
        return out;
    }

    reader.TransferRoots();
    TopoDS_Shape shape = reader.OneShape();
    if (shape.IsNull()) {
        out.error = "STEP file produced null TopoDS_Shape.";
        return out;
    }

    Bnd_Box box;
    BRepBndLib::AddOptimal(shape, box, true, false);
    if (!box.IsVoid()) {
        double xmin, ymin, zmin, xmax, ymax, zmax;
        box.Get(xmin, ymin, zmin, xmax, ymax, zmax);
        out.bbox_mm.dx_mm = xmax - xmin;
        out.bbox_mm.dy_mm = ymax - ymin;
        out.bbox_mm.dz_mm = zmax - zmin;
        out.bbox_mm.valid = true;
    }

    GProp_GProps vprops, sprops;
    BRepGProp::VolumeProperties(shape, vprops);
    BRepGProp::SurfaceProperties(shape, sprops);
    out.bbox_mm.volume_mm3 = vprops.Mass();
    out.bbox_mm.surface_area_mm2 = sprops.Mass();

    for (TopExp_Explorer exp(shape, TopAbs_SOLID); exp.More(); exp.Next()) {
        out.solid_count++;
    }

    struct PlaneGroup {
        gp_Dir dir;
        std::vector<double> offsets;
    };
    std::vector<PlaneGroup> plane_groups;
    std::vector<StepCylinderFeature> raw_cyls;

    for (TopExp_Explorer exp(shape, TopAbs_FACE); exp.More(); exp.Next()) {
        out.face_count++;
        TopoDS_Face face = TopoDS::Face(exp.Current());
        BRepAdaptor_Surface surf(face, true);
        GeomAbs_SurfaceType st = surf.GetType();
        if (st == GeomAbs_Plane) {
            out.planar_face_count++;
            gp_Pln pln = surf.Plane();
            gp_Dir cn = canonical_normal(pln.Axis().Direction());
            gp_Pnt loc = pln.Location();
            double offset = loc.X() * cn.X() + loc.Y() * cn.Y() + loc.Z() * cn.Z();

            bool placed = false;
            for (auto& g : plane_groups) {
                double dot = std::abs(g.dir.X() * cn.X() + g.dir.Y() * cn.Y() + g.dir.Z() * cn.Z());
                if (dot > 0.9995) {
                    // Deduplicate coplanar face offsets within 0.01 mm
                    bool dup = false;
                    for (double existing_off : g.offsets) {
                        if (std::abs(existing_off - offset) < 0.01) {
                            dup = true;
                            break;
                        }
                    }
                    if (!dup) g.offsets.push_back(offset);
                    placed = true;
                    break;
                }
            }
            if (!placed) {
                plane_groups.push_back({cn, {offset}});
            }
        } else if (st == GeomAbs_Cylinder) {
            gp_Cylinder cyl = surf.Cylinder();
            double r = cyl.Radius();
            double diam = 2.0 * r;
            double v0 = surf.FirstVParameter();
            double v1 = surf.LastVParameter();
            double u0 = surf.FirstUParameter();
            double u1 = surf.LastUParameter();
            double depth = std::abs(v1 - v0);
            double arc_rad = std::abs(u1 - u0);

            bool is_hole = (face.Orientation() == TopAbs_REVERSED);
            if (arc_rad < 2.95) {
                // Record blend/fillet radius
                bool dup_r = false;
                for (double er : out.fillet_radii_mm) {
                    if (std::abs(er - r) < 0.01) {
                        dup_r = true;
                        break;
                    }
                }
                if (!dup_r) out.fillet_radii_mm.push_back(r);
            }

            gp_Ax1 ax = cyl.Axis();
            gp_Pnt loc = ax.Location();
            gp_Dir dir = ax.Direction();

            StepCylinderFeature feat;
            feat.diameter_mm = diam;
            feat.depth_mm = depth;
            feat.is_hole = is_hole;
            feat.axis_x = dir.X();
            feat.axis_y = dir.Y();
            feat.axis_z = dir.Z();
            feat.origin_x = loc.X();
            feat.origin_y = loc.Y();
            feat.origin_z = loc.Z();
            feat.face_count = 1;

            if (arc_rad >= 1.5) {
                bool merged = false;
                for (auto& existing : raw_cyls) {
                    if (are_coaxial_same_cyl(existing, feat)) {
                        existing.depth_mm = std::max(existing.depth_mm, feat.depth_mm);
                        existing.face_count += 1;
                        merged = true;
                        break;
                    }
                }
                if (!merged) {
                    raw_cyls.push_back(feat);
                }
            }
        }
    }

    // Build all unique pairwise parallel planar face-to-face distances
    for (auto& g : plane_groups) {
        std::sort(g.offsets.begin(), g.offsets.end());
        for (size_t i = 0; i < g.offsets.size(); ++i) {
            for (size_t j = i + 1; j < g.offsets.size(); ++j) {
                double dist = g.offsets[j] - g.offsets[i];
                if (dist > 0.02) {
                    out.planar_distances.push_back({dist, g.dir.X(), g.dir.Y(), g.dir.Z()});
                }
            }
        }
    }

    std::sort(out.fillet_radii_mm.begin(), out.fillet_radii_mm.end());
    out.cylinders = std::move(raw_cyls);
    out.loaded = true;
    auto t1 = std::chrono::steady_clock::now();
    out.parse_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return out;
}

std::vector<fir::VerifyDiagnostic> StepChecker::verify_against_step(
    const fir::PartSpec& part,
    const StepGeometrySummary& geom,
    double geometric_eps_mm) const {
    std::vector<fir::VerifyDiagnostic> diags;
    if (!geom.loaded || !geom.bbox_mm.valid) {
        diags.push_back({
            "STEP_LOAD_FAILED",
            "STEP_000",
            "step_drift",
            fir::Severity::Critical,
            "Unable to load 3D STEP model for geometric cross-verification: " + geom.error,
            geom.step_path,
            "Provide a valid STEP AP203/AP242 file.",
            "step_path",
            {}
        });
        return diags;
    }

    std::array<double, 3> bb = {geom.bbox_mm.dx_mm, geom.bbox_mm.dy_mm, geom.bbox_mm.dz_mm};
    std::sort(bb.begin(), bb.end());
    double diag = std::sqrt(bb[0] * bb[0] + bb[1] * bb[1] + bb[2] * bb[2]);

    // 1. Envelope check if PartSpec declared bbox_mm
    if (part.bbox_mm.valid) {
        std::array<double, 3> pbb = {part.bbox_mm.dx_mm, part.bbox_mm.dy_mm, part.bbox_mm.dz_mm};
        std::sort(pbb.begin(), pbb.end());
        for (int k = 0; k < 3; ++k) {
            double diff = std::abs(pbb[k] - bb[k]);
            if (diff > std::max(0.25, geometric_eps_mm)) {
                diags.push_back({
                    "STEP_ENVELOPE_DRIFT",
                    "STEP_001",
                    "step_drift",
                    fir::Severity::Error,
                    "2D print envelope extent (" + fmt3(pbb[k]) + " mm) contradicts 3D STEP bounding box (" +
                        fmt3(bb[k]) + " mm); delta = " + fmt3(diff) + " mm.",
                    "2D_sorted=[" + fmt3(pbb[0]) + "," + fmt3(pbb[1]) + "," + fmt3(pbb[2]) +
                        "] vs STEP_sorted=[" + fmt3(bb[0]) + "," + fmt3(bb[1]) + "," + fmt3(bb[2]) + "]",
                    "Verify 2D print revision matches 3D STEP model revision.",
                    "bbox_mm",
                    {}
                });
            }
        }
    }

    // Build cylinder-axis-to-axis pairwise distances for linear hole-spacing matches
    std::vector<double> axis_spacings;
    for (size_t i = 0; i < geom.cylinders.size(); ++i) {
        for (size_t j = i + 1; j < geom.cylinders.size(); ++j) {
            const auto& a = geom.cylinders[i];
            const auto& b = geom.cylinders[j];
            double dot = std::abs(a.axis_x * b.axis_x + a.axis_y * b.axis_y + a.axis_z * b.axis_z);
            if (dot > 0.999) {
                gp_Pnt pa(a.origin_x, a.origin_y, a.origin_z);
                gp_Pnt pb(b.origin_x, b.origin_y, b.origin_z);
                gp_Dir da(a.axis_x, a.axis_y, a.axis_z);
                double d = point_to_axis_dist(pb, pa, da);
                if (d > 0.05) axis_spacings.push_back(d);
            }
        }
    }

    // 2. Check every non-abstained 2D DimensionCallout
    for (size_t i = 0; i < part.dimensions.size(); ++i) {
        const auto& dim = part.dimensions[i];
        if (dim.status == fir::SlotStatus::Abstained || dim.is_reference) continue;

        double nom_mm = fir::to_mm(dim.nominal, dim.unit);
        double mid_nom_mm = nom_mm + 0.5 * fir::to_mm(dim.tol_plus - dim.tol_minus, dim.unit);
        double match_eps = std::max(geometric_eps_mm, 0.06);
        std::string fpath = "dimensions[" + std::to_string(i) + "]";

        // STEP_001 & STEP_004: Linear dimensions (envelope + parallel planar face-to-face / hole-spacing check)
        if (dim.dim_type == fir::DimensionType::Linear) {
            if (nom_mm > diag + match_eps + 0.5) {
                diags.push_back({
                    "STEP_LINEAR_EXCEEDS_ENVELOPE",
                    "STEP_001",
                    "step_drift",
                    fir::Severity::Error,
                    "2D linear dimension '" + dim.id + "' (" + fmt3(nom_mm) + " mm) exceeds 3D STEP envelope diagonal (" +
                        fmt3(diag) + " mm).",
                    "source='" + dim.source_text + "', STEP_bbox=[" + fmt3(bb[0]) + "," + fmt3(bb[1]) + "," + fmt3(bb[2]) + "]",
                    "Check for unit mismatch (INCH vs MM) or 2D/3D revision drift.",
                    fpath,
                    dim.crop
                });
            } else if (!geom.planar_distances.empty()) {
                // Check against all parallel planar face-to-face distances, bbox extents, and parallel hole-to-hole spacings
                double best_err = 1e9;
                double best_val = -1.0;
                auto check_cand = [&](double v) {
                    double e = std::min(std::abs(v - nom_mm), std::abs(v - mid_nom_mm));
                    if (e < best_err) {
                        best_err = e;
                        best_val = v;
                    }
                };
                for (double bval : bb) check_cand(bval);
                for (const auto& pd : geom.planar_distances) check_cand(pd.distance_mm);
                for (double sp : axis_spacings) check_cand(sp);
                // Also allow cylinder depth as linear dimension if planar-axis distance wasn't paired
                for (const auto& c : geom.cylinders) check_cand(c.depth_mm);

                if (best_err > std::max(0.15, match_eps * 2.0)) {
                    diags.push_back({
                        "STEP_PLANAR_LINEAR_DRIFT",
                        "STEP_004",
                        "step_drift",
                        fir::Severity::Error,
                        "2D linear dimension '" + dim.id + "' (" + fmt3(nom_mm) +
                            " mm) does not match any parallel planar face distance, bbox extent, or hole spacing in 3D STEP.",
                        "2D_nom=" + fmt3(nom_mm) + " mm, nearest_STEP_dist=" + fmt3(best_val) +
                            " mm (delta=" + fmt3(best_err) + " mm)",
                        "Verify whether interior step/pocket/width drifted between 2D drawing and 3D STEP model.",
                        fpath,
                        dim.crop
                    });
                }
            }
        }

        // STEP_002 & STEP_003: Cylinder diameter & pattern count
        if (dim.dim_type == fir::DimensionType::Diameter) {
            int matched_count = 0;
            double best_err = 1e9;
            double best_diam = -1.0;

            for (const auto& c : geom.cylinders) {
                if (dim.target_feature_type == fir::FeatureType::CylinderHole && !c.is_hole) continue;
                if (dim.target_feature_type == fir::FeatureType::CylinderBoss && c.is_hole) continue;

                double err = std::min(std::abs(c.diameter_mm - nom_mm), std::abs(c.diameter_mm - mid_nom_mm));
                if (err < best_err) {
                    best_err = err;
                    best_diam = c.diameter_mm;
                }
                if (err <= match_eps) {
                    matched_count++;
                }
            }

            if (matched_count == 0) {
                std::string ev = "2D_diam=" + fmt3(nom_mm) + " mm";
                if (best_diam > 0.0) {
                    ev += ", nearest_STEP_cyl=" + fmt3(best_diam) + " mm (delta=" + fmt3(best_err) + " mm)";
                } else {
                    ev += ", no matching cylindrical faces in STEP";
                }
                diags.push_back({
                    "STEP_DIAMETER_DRIFT",
                    "STEP_002",
                    "step_drift",
                    fir::Severity::Error,
                    "2D diameter callout '" + dim.id + "' (Ø" + fmt3(nom_mm) + " mm) has NO matching cylindrical feature in 3D STEP B-Rep.",
                    ev,
                    "Verify 2D drawing revision matches 3D STEP model; check pilot drill vs nominal thread diameter.",
                    fpath,
                    dim.crop
                });
            } else if (dim.quantity > 1 && matched_count < dim.quantity) {
                diags.push_back({
                    "STEP_HOLE_COUNT_MISMATCH",
                    "STEP_003",
                    "step_drift",
                    fir::Severity::Error,
                    "2D pattern '" + dim.id + "' calls out " + std::to_string(dim.quantity) + "x Ø" + fmt3(nom_mm) +
                        " mm, but 3D STEP B-Rep contains only " + std::to_string(matched_count) + " matching cylindrical feature(s).",
                    "expected_qty=" + std::to_string(dim.quantity) + ", step_qty=" + std::to_string(matched_count),
                    "Confirm hole pattern count between 2D print and 3D STEP model.",
                    fpath,
                    dim.crop
                });
            }
        }

        // STEP_005: Fillet / corner radius verification
        if (dim.dim_type == fir::DimensionType::Radius) {
            double best_err = 1e9;
            double best_r = -1.0;
            for (double r : geom.fillet_radii_mm) {
                double e = std::min(std::abs(r - nom_mm), std::abs(r - mid_nom_mm));
                if (e < best_err) {
                    best_err = e;
                    best_r = r;
                }
            }
            // Also check half-diameters of full cylinders
            for (const auto& c : geom.cylinders) {
                double r = 0.5 * c.diameter_mm;
                double e = std::min(std::abs(r - nom_mm), std::abs(r - mid_nom_mm));
                if (e < best_err) {
                    best_err = e;
                    best_r = r;
                }
            }
            if (best_err > std::max(0.08, match_eps)) {
                diags.push_back({
                    "STEP_RADIUS_DRIFT",
                    "STEP_005",
                    "step_drift",
                    fir::Severity::Error,
                    "2D radius callout '" + dim.id + "' (R" + fmt3(nom_mm) + " mm) has NO matching fillet/arc radius in 3D STEP B-Rep.",
                    "2D_R=" + fmt3(nom_mm) + " mm, nearest_STEP_R=" + fmt3(best_r) + " mm (delta=" + fmt3(best_err) + " mm)",
                    "Verify fillet/blend radius matches 3D STEP model.",
                    fpath,
                    dim.crop
                });
            }
        }

        // STEP_006: Hole / counterbore depth verification
        if (dim.dim_type == fir::DimensionType::Depth) {
            double best_err = 1e9;
            double best_d = -1.0;
            for (const auto& c : geom.cylinders) {
                double e = std::min(std::abs(c.depth_mm - nom_mm), std::abs(c.depth_mm - mid_nom_mm));
                if (e < best_err) {
                    best_err = e;
                    best_d = c.depth_mm;
                }
            }
            for (const auto& pd : geom.planar_distances) {
                double e = std::min(std::abs(pd.distance_mm - nom_mm), std::abs(pd.distance_mm - mid_nom_mm));
                if (e < best_err) {
                    best_err = e;
                    best_d = pd.distance_mm;
                }
            }
            if (best_err > std::max(0.10, match_eps * 1.5)) {
                diags.push_back({
                    "STEP_DEPTH_DRIFT",
                    "STEP_006",
                    "step_drift",
                    fir::Severity::Error,
                    "2D depth callout '" + dim.id + "' (" + fmt3(nom_mm) + " mm) does not match any bore/pocket depth in 3D STEP B-Rep.",
                    "2D_depth=" + fmt3(nom_mm) + " mm, nearest_STEP_depth=" + fmt3(best_d) + " mm (delta=" + fmt3(best_err) + " mm)",
                    "Verify blind-hole or counterbore depth against 3D STEP model.",
                    fpath,
                    dim.crop
                });
            }
        }
    }

    // --- 3-Way STEP AP242 Semantic PMI Cross-Verification (PMI_001..PMI_003) ---
    if (!geom.pmi.embedded_datum_labels.empty()) {
        std::set<std::string> pmi_datums(geom.pmi.embedded_datum_labels.begin(), geom.pmi.embedded_datum_labels.end());
        for (const auto& d : part.defined_datums) {
            if (!pmi_datums.count(d)) {
                diags.push_back({
                    "AP242_PMI_DATUM_MISMATCH",
                    "PMI_001",
                    "pmi_drift",
                    fir::Severity::Error,
                    "2D drawing defines Datum '" + d + "', which does NOT exist in paired 3D STEP AP242 semantic PMI.",
                    "2D_datum=" + d + ", 3D_AP242_datums_count=" + std::to_string(pmi_datums.size()),
                    "Reconcile datum scheme between 2D drawing and 3D MBD STEP AP242 model.",
                    "defined_datums",
                    {}
                });
            }
        }
    }

    if (!geom.pmi.semantic_gdt.empty()) {
        for (size_t i = 0; i < part.gdt_frames.size(); ++i) {
            const auto& gf = part.gdt_frames[i];
            if (gf.status == fir::SlotStatus::Abstained || gf.characteristic == fir::GdtCharacteristic::Unknown) {
                continue;
            }
            double tol_mm = fir::to_mm(gf.tolerance_val, gf.unit);
            std::vector<std::string> gf_datums;
            for (const auto& dr : gf.datums) gf_datums.push_back(dr.label);

            bool char_found = false;
            bool exact_tol_and_drf = false;
            bool drf_match_tol_drift = false;
            double nearest_pmi_tol = -1.0;
            double best_tol_err = 1e9;

            for (const auto& sg : geom.pmi.semantic_gdt) {
                if (sg.characteristic != gf.characteristic) continue;
                char_found = true;
                double err = std::abs(sg.tolerance_mm - tol_mm);
                bool same_drf = (sg.datums == gf_datums);
                if (same_drf && err <= 0.015) {
                    exact_tol_and_drf = true;
                    break;
                }
                if (same_drf && err < best_tol_err) {
                    drf_match_tol_drift = true;
                    best_tol_err = err;
                    nearest_pmi_tol = sg.tolerance_mm;
                } else if (!drf_match_tol_drift && err < best_tol_err) {
                    best_tol_err = err;
                    nearest_pmi_tol = sg.tolerance_mm;
                }
            }

            if (exact_tol_and_drf) continue;

            std::string fpath = "gdt_frames[" + std::to_string(i) + "]";
            if (drf_match_tol_drift) {
                diags.push_back({
                    "AP242_PMI_TOLERANCE_DRIFT",
                    "PMI_002",
                    "pmi_drift",
                    fir::Severity::Error,
                    "2D GD&T frame '" + gf.id + "' tolerance (" + fmt3(tol_mm) + " mm) conflicts with 3D STEP AP242 semantic PMI (" + fmt3(nearest_pmi_tol) + " mm).",
                    "2D_tol=" + fmt3(tol_mm) + " mm, 3D_AP242_tol=" + fmt3(nearest_pmi_tol) + " mm",
                    "Synchronize GD&T tolerance value between 2D print and authoritative 3D STEP AP242 PMI.",
                    fpath,
                    gf.crop
                });
            } else {
                diags.push_back({
                    "AP242_PMI_FCF_DRIFT",
                    "PMI_003",
                    "pmi_drift",
                    fir::Severity::Error,
                    "2D GD&T frame '" + gf.id + "' has NO matching characteristic + datum reference frame in 3D STEP AP242 semantic PMI.",
                    "char_in_AP242=" + std::string(char_found ? "true" : "false") + ", 2D_tol=" + fmt3(tol_mm) + " mm",
                    "Verify feature control frame characteristic and datum stack against 3D STEP AP242 model.",
                    fpath,
                    gf.crop
                });
            }
        }
    }

    return diags;
}

} // namespace printguard
