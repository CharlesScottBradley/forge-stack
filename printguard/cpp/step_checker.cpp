#include "step_checker.hpp"
#include "fir/json_io.hpp"

#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepBndLib.hxx>
#include <BRepGProp.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <GeomAbs_Shape.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <Message.hxx>
#include <STEPCAFControl_Reader.hxx>
#include <STEPControl_Reader.hxx>
#include <TCollection_HAsciiString.hxx>
#include <TDF_LabelSequence.hxx>
#include <TDocStd_Document.hxx>
#include <TopAbs_Orientation.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Solid.hxx>
#include <XCAFDimTolObjects_DatumObject.hxx>
#include <XCAFDimTolObjects_GeomToleranceObject.hxx>
#include <XCAFDoc_Datum.hxx>
#include <XCAFDoc_DimTolTool.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_GeomTolerance.hxx>
#include <XCAFDoc_ShapeTool.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Dir.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <fstream>
#include <functional>
#include <iomanip>
#include <regex>
#include <set>
#include <sstream>
#include <unordered_map>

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

std::string normalize_ident(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char ch : s) {
        if (std::isalnum(ch)) out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

struct ThreadSpecEntry {
    const char* key; // normalized alphanumeric lowercase
    const char* label;
    double major_mm;
    double tap_drill_mm;
    double pitch_mm;
};

// Embedded ASME B1.1 (UNC/UNF) & ISO 261 (Metric) standard thread lookup table
const ThreadSpecEntry* lookup_thread_spec(const std::string& designation) {
    static const std::vector<ThreadSpecEntry> kTable = {
        // Unified Inch (ASME B1.1, ~75% thread tap drill)
        {"440unc",   "#4-40 UNC",   2.845,  2.261, 0.635},
        {"632unc",   "#6-32 UNC",   3.505,  2.705, 0.794},
        {"832unc",   "#8-32 UNC",   4.166,  3.454, 0.794},
        {"1024unc",  "#10-24 UNC",  4.826,  3.797, 1.058},
        {"1032unf",  "#10-32 UNF",  4.826,  4.039, 0.794},
        {"1420unc",  "1/4-20 UNC",  6.350,  5.105, 1.270},
        {"025020unc","1/4-20 UNC",  6.350,  5.105, 1.270},
        {"1428unf",  "1/4-28 UNF",  6.350,  5.410, 0.907},
        {"51618unc", "5/16-18 UNC", 7.938,  6.528, 1.411},
        {"51624unf", "5/16-24 UNF", 7.938,  6.909, 1.058},
        {"3816unc",  "3/8-16 UNC",  9.525,  7.938, 1.588},
        {"3824unf",  "3/8-24 UNF",  9.525,  8.433, 1.058},
        {"1213unc",  "1/2-13 UNC",  12.700, 10.719, 1.954},
        {"1220unf",  "1/2-20 UNF",  12.700, 11.506, 1.270},
        // ISO Metric Coarse & Fine (ISO 261)
        {"m2x04",    "M2x0.4",      2.000,  1.600, 0.400},
        {"m2",       "M2x0.4",      2.000,  1.600, 0.400},
        {"m25x045",  "M2.5x0.45",   2.500,  2.050, 0.450},
        {"m3x05",    "M3x0.5",      3.000,  2.500, 0.500},
        {"m3",       "M3x0.5",      3.000,  2.500, 0.500},
        {"m4x07",    "M4x0.7",      4.000,  3.300, 0.700},
        {"m4",       "M4x0.7",      4.000,  3.300, 0.700},
        {"m5x08",    "M5x0.8",      5.000,  4.200, 0.800},
        {"m5",       "M5x0.8",      5.000,  4.200, 0.800},
        {"m6x10",    "M6x1.0",      6.000,  5.000, 1.000},
        {"m6x1",     "M6x1.0",      6.000,  5.000, 1.000},
        {"m6",       "M6x1.0",      6.000,  5.000, 1.000},
        {"m8x125",   "M8x1.25",     8.000,  6.750, 1.250},
        {"m8",       "M8x1.25",     8.000,  6.750, 1.250},
        {"m10x15",   "M10x1.5",     10.000, 8.500, 1.500},
        {"m10x150",  "M10x1.5",     10.000, 8.500, 1.500},
        {"m10",      "M10x1.5",     10.000, 8.500, 1.500},
        {"m12x175",  "M12x1.75",    12.000, 10.250, 1.750},
        {"m12",      "M12x1.75",    12.000, 10.250, 1.750},
        {"m16x20",   "M16x2.0",     16.000, 14.000, 2.000},
        {"m16x2",    "M16x2.0",     16.000, 14.000, 2.000},
        {"m16",      "M16x2.0",     16.000, 14.000, 2.000},
        {"m20x25",   "M20x2.5",     20.000, 17.500, 2.500},
        {"m20",      "M20x2.5",     20.000, 17.500, 2.500},
        {"m24x30",   "M24x3.0",     24.000, 21.000, 3.000},
        {"m24",      "M24x3.0",     24.000, 21.000, 3.000},
    };
    std::string norm = normalize_ident(designation);
    // Strip trailing thread class tokens like 2b, 3b, 2a, 6h, 6g
    for (const char* suf : {"2b", "3b", "2a", "3a", "6h", "6g"}) {
        std::string sfx(suf);
        if (norm.size() > sfx.size() + 2 &&
            norm.compare(norm.size() - sfx.size(), sfx.size(), sfx) == 0) {
            norm.erase(norm.size() - sfx.size());
            break;
        }
    }
    for (const auto& entry : kTable) {
        if (norm == entry.key) return &entry;
    }
    // Prefix match for strings like "1420unc2b..."
    for (const auto& entry : kTable) {
        std::string k(entry.key);
        if (k.size() >= 4 && norm.rfind(k, 0) == 0) return &entry;
    }
    return nullptr;
}

void parse_step_pmi_and_assembly(
    const std::string& step_path,
    StepPmiSummary& pmi,
    StepAssemblySummary& asm_out) {
    std::ifstream ifs(step_path);
    if (!ifs.is_open()) return;

    // Fast single-pass ISO-10303-21 Part-21 statement reader (handles multi-line complex entities)
    std::unordered_map<int, std::string> entities;
    entities.reserve(4096);

    // Assembly graph maps
    std::unordered_map<int, std::string> product_name_by_id;
    std::unordered_map<int, int> pdf_to_product; // PRODUCT_DEFINITION_FORMATION* -> PRODUCT
    std::unordered_map<int, int> pd_to_pdf;      // PRODUCT_DEFINITION -> PRODUCT_DEFINITION_FORMATION*
    std::unordered_map<int, std::vector<int>> nauo_children; // parent_pd -> [child_pd, ...]
    std::set<int> all_parents;
    std::set<int> all_children;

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

    std::regex re_first_quote(R"('([^']*)')");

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

        // Assembly hierarchy entities
        if (body.find("PRODUCT(") != std::string::npos &&
            body.find("PRODUCT_DEFINITION") == std::string::npos &&
            body.find("PRODUCT_CONTEXT") == std::string::npos &&
            body.find("PRODUCT_RELATED") == std::string::npos &&
            body.find("PRODUCT_CATEGORY") == std::string::npos) {
            std::smatch m;
            if (std::regex_search(body, m, re_first_quote)) {
                product_name_by_id[id] = m[1].str();
            }
        } else if (body.find("PRODUCT_DEFINITION_FORMATION") != std::string::npos) {
            auto refs = extract_ref_ids(body);
            if (!refs.empty()) pdf_to_product[id] = refs[0];
        } else if (body.find("PRODUCT_DEFINITION(") != std::string::npos) {
            auto refs = extract_ref_ids(body);
            if (!refs.empty()) pd_to_pdf[id] = refs[0];
        } else if (body.find("NEXT_ASSEMBLY_USAGE_OCCURRENCE(") != std::string::npos) {
            auto refs = extract_ref_ids(body);
            if (refs.size() >= 2) {
                int parent_pd = refs[0];
                int child_pd = refs[1];
                nauo_children[parent_pd].push_back(child_pd);
                all_parents.insert(parent_pd);
                all_children.insert(child_pd);
                asm_out.nauo_edges++;
            }
        }

        // PMI-relevant entities
        if (body.find("TOLERANCE") != std::string::npos ||
            body.find("DATUM") != std::string::npos ||
            body.find("DIMENSIONAL_SIZE") != std::string::npos ||
            body.find("DIMENSIONAL_LOCATION") != std::string::npos ||
            body.find("LENGTH_MEASURE") != std::string::npos) {
            entities[id] = std::move(body);
        }
    }

    // Resolve STEP Assembly Tree (recursively expand NAUO DAG to exact leaf occurrence counts)
    auto pd_to_name = [&](int pd_id) -> std::string {
        auto it1 = pd_to_pdf.find(pd_id);
        if (it1 == pd_to_pdf.end()) return "PD_" + std::to_string(pd_id);
        auto it2 = pdf_to_product.find(it1->second);
        if (it2 == pdf_to_product.end()) return "PDF_" + std::to_string(it1->second);
        auto it3 = product_name_by_id.find(it2->second);
        if (it3 == product_name_by_id.end()) return "PROD_" + std::to_string(it2->second);
        return it3->second;
    };

    if (asm_out.nauo_edges > 0) {
        asm_out.is_assembly = true;
        std::vector<int> roots;
        for (int p : all_parents) {
            if (!all_children.count(p)) roots.push_back(p);
        }
        if (roots.empty() && !all_parents.empty()) roots.push_back(*all_parents.begin());
        if (!roots.empty()) asm_out.root_product = pd_to_name(roots[0]);

        std::map<std::string, int> leaf_counts;
        std::function<void(int, int)> dfs = [&](int node_pd, int depth) {
            if (depth > 16) return;
            auto it = nauo_children.find(node_pd);
            if (it == nauo_children.end() || it->second.empty()) {
                leaf_counts[pd_to_name(node_pd)] += 1;
                asm_out.total_leaf_instances += 1;
                return;
            }
            for (int child_pd : it->second) {
                dfs(child_pd, depth + 1);
            }
        };
        for (int r : roots) dfs(r, 0);
        for (const auto& [cname, cnt] : leaf_counts) {
            asm_out.leaf_components.push_back({cname, cnt});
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
}

fir::GdtCharacteristic characteristic_from_xde_type(XCAFDimTolObjects_GeomToleranceType t) {
    switch (t) {
        case XCAFDimTolObjects_GeomToleranceType_Position: return fir::GdtCharacteristic::Position;
        case XCAFDimTolObjects_GeomToleranceType_Flatness: return fir::GdtCharacteristic::Flatness;
        case XCAFDimTolObjects_GeomToleranceType_Straightness: return fir::GdtCharacteristic::Straightness;
        case XCAFDimTolObjects_GeomToleranceType_CircularityOrRoundness: return fir::GdtCharacteristic::Circularity;
        case XCAFDimTolObjects_GeomToleranceType_Cylindricity: return fir::GdtCharacteristic::Cylindricity;
        case XCAFDimTolObjects_GeomToleranceType_Perpendicularity: return fir::GdtCharacteristic::Perpendicularity;
        case XCAFDimTolObjects_GeomToleranceType_Parallelism: return fir::GdtCharacteristic::Parallelism;
        case XCAFDimTolObjects_GeomToleranceType_Angularity: return fir::GdtCharacteristic::Angularity;
        case XCAFDimTolObjects_GeomToleranceType_ProfileOfSurface: return fir::GdtCharacteristic::ProfileOfSurface;
        case XCAFDimTolObjects_GeomToleranceType_ProfileOfLine: return fir::GdtCharacteristic::ProfileOfLine;
        case XCAFDimTolObjects_GeomToleranceType_CircularRunout: return fir::GdtCharacteristic::CircularRunout;
        case XCAFDimTolObjects_GeomToleranceType_TotalRunout: return fir::GdtCharacteristic::TotalRunout;
        case XCAFDimTolObjects_GeomToleranceType_Concentricity:
        case XCAFDimTolObjects_GeomToleranceType_Coaxiality: return fir::GdtCharacteristic::Concentricity;
        case XCAFDimTolObjects_GeomToleranceType_Symmetry: return fir::GdtCharacteristic::Symmetry;
        default: return fir::GdtCharacteristic::Unknown;
    }
}

void bind_ap242_pmi_via_xde(const std::string& step_path, StepPmiSummary& pmi) {
    if (pmi.schema_name != "AP242") return;
    try {
        Handle(TDocStd_Document) doc = new TDocStd_Document("MDTV-XCAF");
        STEPCAFControl_Reader caf_reader;
        caf_reader.SetGDTMode(Standard_True);
        caf_reader.SetNameMode(Standard_True);
        if (caf_reader.ReadFile(step_path.c_str()) != IFSelect_RetDone) return;
        if (!caf_reader.Transfer(doc)) return;

        Handle(XCAFDoc_DimTolTool) dt_tool = XCAFDoc_DocumentTool::DimTolTool(doc->Main());
        Handle(XCAFDoc_ShapeTool) sh_tool = XCAFDoc_DocumentTool::ShapeTool(doc->Main());
        if (dt_tool.IsNull() || sh_tool.IsNull()) return;

        pmi.xde_parsed = true;
        TDF_LabelSequence tol_labels;
        dt_tool->GetGeomToleranceLabels(tol_labels);

        auto inspect_shape_faces = [](const TopoDS_Shape& s, int& face_cnt, std::set<std::string>& ftypes) {
            if (s.IsNull()) return;
            for (TopExp_Explorer ex(s, TopAbs_FACE); ex.More(); ex.Next()) {
                face_cnt++;
                BRepAdaptor_Surface surf(TopoDS::Face(ex.Current()), true);
                GeomAbs_SurfaceType st = surf.GetType();
                if (st == GeomAbs_Plane) ftypes.insert("Plane");
                else if (st == GeomAbs_Cylinder) ftypes.insert("Cylinder");
                else ftypes.insert("Freeform");
            }
        };

        for (Standard_Integer idx = 1; idx <= tol_labels.Length(); ++idx) {
            TDF_Label lbl = tol_labels.Value(idx);
            Handle(XCAFDoc_GeomTolerance) gt_attr;
            if (!lbl.FindAttribute(XCAFDoc_GeomTolerance::GetID(), gt_attr) || gt_attr.IsNull()) continue;
            Handle(XCAFDimTolObjects_GeomToleranceObject) gt_obj = gt_attr->GetObject();
            if (gt_obj.IsNull()) continue;

            fir::GdtCharacteristic ch = characteristic_from_xde_type(gt_obj->GetType());
            if (ch == fir::GdtCharacteristic::Unknown) continue;
            std::string sem_name;
            if (!gt_obj->GetSemanticName().IsNull()) {
                sem_name = gt_obj->GetSemanticName()->ToCString();
            }
            // Note: STEPCAFControl_Reader converts length values into OCCT system units (mm by default)
            double raw_val = gt_obj->GetValue();
            double tol_mm = raw_val;

            // Collect concrete TopoDS_Face bindings via XDE RefShapeLabel
            TDF_LabelSequence ref_first, ref_second;
            XCAFDoc_DimTolTool::GetRefShapeLabel(lbl, ref_first, ref_second);
            int bound_faces = 0;
            std::set<std::string> face_types;
            for (Standard_Integer k = 1; k <= ref_first.Length(); ++k) {
                inspect_shape_faces(sh_tool->GetShape(ref_first.Value(k)), bound_faces, face_types);
            }
            for (Standard_Integer k = 1; k <= ref_second.Length(); ++k) {
                inspect_shape_faces(sh_tool->GetShape(ref_second.Value(k)), bound_faces, face_types);
            }

            if (bound_faces == 0) continue;
            pmi.xde_bound_gdt_count++;
            pmi.xde_bound_face_count += bound_faces;

            // Resolve XDE datum labels referenced by this tolerance
            std::vector<std::string> xde_datums;
            TDF_LabelSequence d_labels;
            if (XCAFDoc_DimTolTool::GetDatumWithObjectOfTolerLabels(lbl, d_labels)) {
                for (Standard_Integer k = 1; k <= d_labels.Length(); ++k) {
                    Handle(XCAFDoc_Datum) dat_attr;
                    if (d_labels.Value(k).FindAttribute(XCAFDoc_Datum::GetID(), dat_attr) && !dat_attr.IsNull()) {
                        Handle(XCAFDimTolObjects_DatumObject) dobj = dat_attr->GetObject();
                        if (!dobj.IsNull() && !dobj->GetName().IsNull()) {
                            std::string dn = dobj->GetName()->ToCString();
                            // Normalize datum token (strip whitespace)
                            std::string clean_dn;
                            for (char c : dn) {
                                if (std::isalnum(static_cast<unsigned char>(c))) {
                                    clean_dn.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
                                }
                            }
                            if (!clean_dn.empty()) xde_datums.push_back(clean_dn);
                        }
                    }
                }
            }

            // Attach XDE face bindings onto matching semantic_gdt record:
            // Pass 1: Exact AP242 semantic name + characteristic match (primary key)
            bool attached = false;
            if (!sem_name.empty()) {
                for (auto& sg : pmi.semantic_gdt) {
                    if (sg.characteristic == ch && sg.name == sem_name && sg.bound_face_count == 0) {
                        sg.bound_face_count = bound_faces;
                        sg.bound_face_types.assign(face_types.begin(), face_types.end());
                        attached = true;
                        break;
                    }
                }
            }
            // Pass 2: Match by characteristic + tolerance value (either mm or inch-scaled) + datum stack
            if (!attached) {
                for (auto& sg : pmi.semantic_gdt) {
                    if (sg.characteristic != ch || sg.bound_face_count != 0) continue;
                    bool tol_ok = (tol_mm <= 0.0) ||
                                  (std::abs(sg.tolerance_mm - tol_mm) <= 0.02) ||
                                  (pmi.unit_is_inch && std::abs(sg.tolerance_mm - tol_mm * 25.4) <= 0.02);
                    bool drf_ok = xde_datums.empty() || sg.datums == xde_datums;
                    if (tol_ok && drf_ok) {
                        sg.bound_face_count = bound_faces;
                        sg.bound_face_types.assign(face_types.begin(), face_types.end());
                        attached = true;
                        break;
                    }
                }
            }
            // Pass 3: Fallback match by characteristic + tolerance only (when XDE datum order differs)
            if (!attached && tol_mm > 0.0) {
                for (auto& sg : pmi.semantic_gdt) {
                    if (sg.characteristic != ch || sg.bound_face_count != 0) continue;
                    bool tol_ok = (std::abs(sg.tolerance_mm - tol_mm) <= 0.02) ||
                                  (pmi.unit_is_inch && std::abs(sg.tolerance_mm - tol_mm * 25.4) <= 0.02);
                    if (tol_ok) {
                        sg.bound_face_count = bound_faces;
                        sg.bound_face_types.assign(face_types.begin(), face_types.end());
                        attached = true;
                        break;
                    }
                }
            }
            if (!attached && tol_mm > 0.0) {
                StepSemanticGdt sg;
                sg.name = sem_name.empty() ? ("XDE_GDT_" + std::to_string(idx)) : sem_name;
                sg.characteristic = ch;
                sg.tolerance_mm = tol_mm;
                sg.datums = std::move(xde_datums);
                sg.bound_face_count = bound_faces;
                sg.bound_face_types.assign(face_types.begin(), face_types.end());
                pmi.semantic_gdt.push_back(std::move(sg));
            }
        }
    } catch (...) {
        // Keep Part-21 parsed PMI intact if an AP242 file has non-standard XDE entities
    }
}

} // namespace

StepGeometrySummary StepChecker::inspect_step(const std::string& step_path) const {
    auto t0 = std::chrono::steady_clock::now();
    StepGeometrySummary out;
    out.step_path = step_path;

    // Suppress stray OCCT diagnostic text on stdout before any XDE/STEP reads so CLI always emits pure JSON
    Message::DefaultMessenger()->RemovePrinters(STANDARD_TYPE(Message_Printer));

    parse_step_pmi_and_assembly(step_path, out.pmi, out.assembly);
    bind_ap242_pmi_via_xde(step_path, out.pmi);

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

    struct SolidEntry {
        TopoDS_Solid solid;
        double xmin = 0, ymin = 0, zmin = 0, xmax = 0, ymax = 0, zmax = 0;
        bool valid_box = false;
    };
    std::vector<SolidEntry> solids;
    for (TopExp_Explorer exp(shape, TopAbs_SOLID); exp.More(); exp.Next()) {
        out.solid_count++;
        TopoDS_Solid sol = TopoDS::Solid(exp.Current());
        Bnd_Box sbox;
        BRepBndLib::Add(sol, sbox, false);
        SolidEntry se;
        se.solid = sol;
        if (!sbox.IsVoid()) {
            sbox.Get(se.xmin, se.ymin, se.zmin, se.xmax, se.ymax, se.zmax);
            se.valid_box = true;
        }
        solids.push_back(std::move(se));
    }

    // ASM_003 precomputation: fast AABB prefilter + exact OCCT Boolean intersection volume for multi-solid STEP assemblies
    if (solids.size() >= 2 && solids.size() <= 48) {
        constexpr double kMargin = 0.05; // ignore flush-touching mating faces
        for (size_t i = 0; i < solids.size(); ++i) {
            if (!solids[i].valid_box) continue;
            for (size_t j = i + 1; j < solids.size(); ++j) {
                if (!solids[j].valid_box) continue;
                bool overlap = (solids[i].xmin + kMargin < solids[j].xmax - kMargin) &&
                               (solids[j].xmin + kMargin < solids[i].xmax - kMargin) &&
                               (solids[i].ymin + kMargin < solids[j].ymax - kMargin) &&
                               (solids[j].ymin + kMargin < solids[i].ymax - kMargin) &&
                               (solids[i].zmin + kMargin < solids[j].zmax - kMargin) &&
                               (solids[j].zmin + kMargin < solids[i].zmax - kMargin);
                if (!overlap) continue;
                try {
                    BRepAlgoAPI_Common common(solids[i].solid, solids[j].solid);
                    if (common.IsDone() && !common.Shape().IsNull()) {
                        GProp_GProps cprops;
                        BRepGProp::VolumeProperties(common.Shape(), cprops);
                        double ivol = std::abs(cprops.Mass());
                        if (ivol > 0.25) {
                            out.assembly.interferences.push_back({static_cast<int>(i), static_cast<int>(j), ivol});
                        }
                    }
                } catch (...) {}
            }
        }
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
        } else if (st == GeomAbs_BSplineSurface || st == GeomAbs_BezierSurface) {
            out.nurbs.nurbs_face_count++;
            GProp_GProps fprops;
            BRepGProp::SurfaceProperties(face, fprops);
            double farea = std::abs(fprops.Mass());
            out.nurbs.freeform_surface_area_mm2 += farea;
            bool degen = (farea < 1e-6) ||
                         (surf.UContinuity() == GeomAbs_C0) ||
                         (surf.VContinuity() == GeomAbs_C0);
            if (degen) out.nurbs.degenerate_nurbs_faces++;
        } else if (st == GeomAbs_SurfaceOfRevolution || st == GeomAbs_SurfaceOfExtrusion ||
                   st == GeomAbs_Torus || st == GeomAbs_Sphere || st == GeomAbs_Cone) {
            out.nurbs.freeform_analytic_face_count++;
            GProp_GProps fprops;
            BRepGProp::SurfaceProperties(face, fprops);
            out.nurbs.freeform_surface_area_mm2 += std::abs(fprops.Mass());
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
            const StepSemanticGdt* matched_sg = nullptr;

            for (const auto& sg : geom.pmi.semantic_gdt) {
                if (sg.characteristic != gf.characteristic) continue;
                char_found = true;
                double err = std::abs(sg.tolerance_mm - tol_mm);
                bool same_drf = (sg.datums == gf_datums);
                if (same_drf && err <= 0.015) {
                    exact_tol_and_drf = true;
                    // Prefer an XDE face-bound match if multiple frames share characteristic + tol + DRF
                    if (!matched_sg || sg.bound_face_count > matched_sg->bound_face_count) {
                        matched_sg = &sg;
                    }
                    continue;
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

            if (exact_tol_and_drf) {
                // PMI_004: Verify 2D target feature type against XDE-bound 3D TopoDS_Face geometry
                if (matched_sg && matched_sg->bound_face_count > 0 && !matched_sg->bound_face_types.empty()) {
                    auto has_ft = [&](const std::string& t) {
                        return std::find(matched_sg->bound_face_types.begin(), matched_sg->bound_face_types.end(), t) != matched_sg->bound_face_types.end();
                    };
                    bool conflict = false;
                    if (gf.target_feature_type == fir::FeatureType::Plane && !has_ft("Plane")) {
                        conflict = true;
                    } else if ((gf.target_feature_type == fir::FeatureType::CylinderHole ||
                                gf.target_feature_type == fir::FeatureType::CylinderBoss) &&
                               !has_ft("Cylinder")) {
                        conflict = true;
                    } else if (gf.target_feature_type == fir::FeatureType::FreeformSurface &&
                               !has_ft("Freeform")) {
                        conflict = true;
                    }
                    if (conflict) {
                        std::string ft_csv;
                        for (size_t k = 0; k < matched_sg->bound_face_types.size(); ++k) {
                            if (k > 0) ft_csv += ",";
                            ft_csv += matched_sg->bound_face_types[k];
                        }
                        diags.push_back({
                            "AP242_PMI_FACE_TYPE_CONFLICT",
                            "PMI_004",
                            "pmi_drift",
                            fir::Severity::Error,
                            "2D GD&T frame '" + gf.id + "' targets a " + fir::to_string(gf.target_feature_type) +
                                ", but XDE-bound 3D STEP AP242 TopoDS_Face geometry is [" + ft_csv + "] (" +
                                std::to_string(matched_sg->bound_face_count) + " bound face(s)).",
                            "2D_target=" + fir::to_string(gf.target_feature_type) + ", 3D_XDE_faces=[" + ft_csv + "]",
                            "Verify 2D leader attachment matches the B-Rep face bound in the 3D STEP AP242 PMI model.",
                            "gdt_frames[" + std::to_string(i) + "]",
                            gf.crop
                        });
                    }
                }
                continue;
            }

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

    // --- Thread Tap-Drill / Minor-Diameter & Depth Metrology (STEP_007) ---
    for (size_t i = 0; i < part.thread_callouts.size(); ++i) {
        const auto& tc = part.thread_callouts[i];
        if (tc.status == fir::SlotStatus::Abstained) continue;
        std::string fpath = "thread_callouts[" + std::to_string(i) + "]";
        const ThreadSpecEntry* spec = lookup_thread_spec(tc.designation);
        if (!spec) {
            diags.push_back({
                "STEP_THREAD_UNKNOWN_SPEC",
                "STEP_007",
                "thread",
                fir::Severity::Warning,
                "Thread callout '" + tc.designation + "' is not in embedded ASME B1.1 / ISO 261 table; manual review required.",
                tc.source_text,
                "Use standard ASME B1.1 UNC/UNF or ISO 261 Metric thread designation.",
                fpath,
                tc.crop
            });
            continue;
        }
        // Internal threads should match tap-drill minor diameter (+/- 0.35 mm) or cosmetic major diameter (+/- 0.12 mm);
        // external threads should match major diameter (+/- 0.20 mm) on cylindrical boss.
        int matched_qty = 0;
        double max_matched_depth = 0.0;
        double best_err = 1e9;
        double nearest_d = -1.0;

        for (const auto& c : geom.cylinders) {
            if (tc.is_internal && !c.is_hole) continue;
            if (!tc.is_internal && c.is_hole) continue;

            double err_tap = tc.is_internal ? std::abs(c.diameter_mm - spec->tap_drill_mm) : 1e9;
            double err_maj = std::abs(c.diameter_mm - spec->major_mm);
            double err = std::min(err_tap, err_maj);
            if (err < best_err) {
                best_err = err;
                nearest_d = c.diameter_mm;
            }
            bool diam_ok = tc.is_internal
                ? (err_tap <= 0.35 || err_maj <= 0.12)
                : (err_maj <= 0.20);
            if (diam_ok) {
                matched_qty++;
                max_matched_depth = std::max(max_matched_depth, c.depth_mm);
            }
        }

        if (matched_qty < std::max(1, tc.quantity)) {
            diags.push_back({
                "STEP_THREAD_DIAMETER_DRIFT",
                "STEP_007",
                "thread",
                fir::Severity::Error,
                "Thread callout '" + std::string(spec->label) + "' (" + std::to_string(tc.quantity) + "x " +
                    (tc.is_internal ? "internal, tap-drill " + fmt3(spec->tap_drill_mm) + " mm" : "external, major " + fmt3(spec->major_mm) + " mm") +
                    ") matched only " + std::to_string(matched_qty) + " cylinder(s) in 3D STEP.",
                "expected_tap_mm=" + fmt3(spec->tap_drill_mm) + ", major_mm=" + fmt3(spec->major_mm) +
                    ", nearest_STEP_cyl=" + fmt3(nearest_d) + " mm",
                "Verify pilot tap-drill hole diameter (not clearance hole) and feature count in 3D STEP model.",
                fpath,
                tc.crop
            });
        } else if (tc.depth_mm > 0.0 && max_matched_depth + 0.25 < tc.depth_mm) {
            diags.push_back({
                "STEP_THREAD_DEPTH_INSUFFICIENT",
                "STEP_007",
                "thread",
                fir::Severity::Error,
                "Thread callout '" + std::string(spec->label) + "' requires " + fmt3(tc.depth_mm) +
                    " mm thread depth, but matching 3D STEP bore is only " + fmt3(max_matched_depth) + " mm deep.",
                "required_depth_mm=" + fmt3(tc.depth_mm) + ", step_depth_mm=" + fmt3(max_matched_depth),
                "Increase blind hole depth in 3D CAD to accommodate full thread plus tap lead.",
                fpath,
                tc.crop
            });
        }
    }

    // --- Freeform NURBS / B-Spline Surface Metrology (STEP_008) ---
    if (geom.nurbs.degenerate_nurbs_faces > 0) {
        diags.push_back({
            "STEP_NURBS_DEGENERATE_SURFACE",
            "STEP_008",
            "nurbs",
            fir::Severity::Error,
            "3D STEP model contains " + std::to_string(geom.nurbs.degenerate_nurbs_faces) +
                " degenerate or C0-discontinuous NURBS/B-Spline face(s).",
            "nurbs_faces=" + std::to_string(geom.nurbs.nurbs_face_count) +
                ", degenerate=" + std::to_string(geom.nurbs.degenerate_nurbs_faces),
            "Heal C0 kinks or zero-area trimmed B-Spline faces before 5-axis CAM surfacing.",
            "step_path",
            {}
        });
    }
    for (size_t i = 0; i < part.gdt_frames.size(); ++i) {
        const auto& gf = part.gdt_frames[i];
        if (gf.status == fir::SlotStatus::Abstained) continue;
        // ASME Y14.5 "ALL OVER" surface profile legally governs planar/cylindrical exterior shells as well
        std::string src_up = gf.source_text;
        for (auto& ch : src_up) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        bool is_all_over = (src_up.find("ALL OVER") != std::string::npos);
        if (!is_all_over &&
            gf.target_feature_type == fir::FeatureType::FreeformSurface &&
            geom.nurbs.nurbs_face_count == 0 && geom.nurbs.freeform_analytic_face_count == 0) {
            diags.push_back({
                "STEP_NURBS_MISSING_SURFACE",
                "STEP_008",
                "nurbs",
                fir::Severity::Error,
                "2D GD&T frame '" + gf.id + "' targets a FreeformSurface, but 3D STEP B-Rep contains 0 NURBS/Bezier/freeform faces.",
                "nurbs_faces=0, freeform_analytic_faces=0, planar_faces=" + std::to_string(geom.planar_face_count),
                "Confirm 3D STEP model contains the lofted/freeform surface matching the 2D profile callout.",
                "gdt_frames[" + std::to_string(i) + "]",
                gf.crop
            });
        }
    }

    // --- Multi-Part STEP Assembly BOM Reconciliation & Interference (ASM_001..ASM_003) ---
    if (geom.assembly.is_assembly && !part.bom_items.empty()) {
        std::map<std::string, const StepAssemblyComponent*> step_by_norm;
        std::set<std::string> matched_step_keys;
        for (const auto& comp : geom.assembly.leaf_components) {
            step_by_norm[normalize_ident(comp.name)] = &comp;
        }

        for (size_t i = 0; i < part.bom_items.size(); ++i) {
            const auto& bi = part.bom_items[i];
            if (bi.status == fir::SlotStatus::Abstained) continue;
            std::string fpath = "bom_items[" + std::to_string(i) + "]";
            std::string k_pn = normalize_ident(bi.part_number);
            std::string k_nom = normalize_ident(bi.nomenclature);

            const StepAssemblyComponent* hit = nullptr;
            std::string hit_key;
            if (!k_pn.empty() && step_by_norm.count(k_pn)) {
                hit = step_by_norm[k_pn];
                hit_key = k_pn;
            } else if (!k_nom.empty() && step_by_norm.count(k_nom)) {
                hit = step_by_norm[k_nom];
                hit_key = k_nom;
            } else {
                // Substring fallback (e.g. BOM "19200-l-bracket" matching STEP "l-bracket")
                for (const auto& [sk, scomp] : step_by_norm) {
                    if (sk.size() >= 3 && ((!k_pn.empty() && (k_pn.find(sk) != std::string::npos || sk.find(k_pn) != std::string::npos)) ||
                                           (!k_nom.empty() && (k_nom.find(sk) != std::string::npos || sk.find(k_nom) != std::string::npos)))) {
                        hit = scomp;
                        hit_key = sk;
                        break;
                    }
                }
            }

            if (!hit) {
                diags.push_back({
                    "STEP_ASM_BOM_COMPONENT_MISSING",
                    "ASM_001",
                    "assembly",
                    fir::Severity::Error,
                    "2D BOM item '" + bi.part_number + "' (" + bi.nomenclature + ") is MISSING from 3D STEP assembly '" + geom.assembly.root_product + "'.",
                    "bom_part=" + bi.part_number + ", step_leaf_types=" + std::to_string(geom.assembly.leaf_components.size()),
                    "Add missing component to 3D STEP assembly or remove obsolete row from 2D Parts List.",
                    fpath,
                    bi.crop
                });
            } else {
                matched_step_keys.insert(hit_key);
                if (bi.quantity != hit->occurrence_count) {
                    diags.push_back({
                        "STEP_ASM_BOM_QTY_MISMATCH",
                        "ASM_002",
                        "assembly",
                        fir::Severity::Error,
                        "2D BOM quantity (" + std::to_string(bi.quantity) + ") for '" + bi.part_number +
                            "' contradicts 3D STEP NAUO occurrence count (" + std::to_string(hit->occurrence_count) + " for '" + hit->name + "').",
                        "bom_qty=" + std::to_string(bi.quantity) + ", step_nauo_qty=" + std::to_string(hit->occurrence_count),
                        "Reconcile Parts List quantities against 3D STEP NEXT_ASSEMBLY_USAGE_OCCURRENCE graph.",
                        fpath,
                        bi.crop
                    });
                }
            }
        }

        // Flag extra un-called-out 3D STEP leaf components missing from the 2D BOM
        for (const auto& [sk, scomp] : step_by_norm) {
            if (!matched_step_keys.count(sk)) {
                diags.push_back({
                    "STEP_ASM_EXTRA_COMPONENT",
                    "ASM_001",
                    "assembly",
                    fir::Severity::Error,
                    "3D STEP assembly '" + geom.assembly.root_product + "' contains " + std::to_string(scomp->occurrence_count) +
                        "x '" + scomp->name + "' NOT listed in 2D BOM.",
                    "step_component=" + scomp->name + ", step_qty=" + std::to_string(scomp->occurrence_count),
                    "Add missing 3D component to the 2D Parts List or suppress reference geometry in STEP export.",
                    "bom_items",
                    {}
                });
            }
        }
    }

    // ASM_003: Exact OpenCascade solid-to-solid interference check
    for (const auto& inf : geom.assembly.interferences) {
        diags.push_back({
            "STEP_ASSEMBLY_INTERFERENCE",
            "ASM_003",
            "assembly",
            fir::Severity::Error,
            "3D STEP assembly solids #" + std::to_string(inf.solid_a) + " and #" + std::to_string(inf.solid_b) +
                " physically intersect (interference volume = " + fmt3(inf.volume_mm3) + " mm^3).",
            "solid_a=" + std::to_string(inf.solid_a) + ", solid_b=" + std::to_string(inf.solid_b) +
                ", vol_mm3=" + fmt3(inf.volume_mm3),
            "Resolve physical component collision in 3D CAD assembly before releasing manufacturing TDP.",
            "step_path",
            {}
        });
    }

    return diags;
}

} // namespace printguard
