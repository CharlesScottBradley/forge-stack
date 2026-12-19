#include "y145_validator.hpp"
#include "fir/json_io.hpp"

#include <z3++.h>
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>

namespace printguard {

namespace {

bool is_prohibited_datum_letter(const std::string& lbl) {
    return lbl == "I" || lbl == "O" || lbl == "Q";
}

bool supports_diameter_zone(fir::GdtCharacteristic c) {
    return c == fir::GdtCharacteristic::Position ||
           c == fir::GdtCharacteristic::Perpendicularity ||
           c == fir::GdtCharacteristic::Parallelism ||
           c == fir::GdtCharacteristic::Angularity ||
           c == fir::GdtCharacteristic::Straightness ||
           c == fir::GdtCharacteristic::Concentricity;
}

bool supports_material_condition(fir::GdtCharacteristic c, fir::FeatureType ft) {
    if (c == fir::GdtCharacteristic::Flatness ||
        c == fir::GdtCharacteristic::Circularity ||
        c == fir::GdtCharacteristic::Cylindricity ||
        c == fir::GdtCharacteristic::CircularRunout ||
        c == fir::GdtCharacteristic::TotalRunout ||
        c == fir::GdtCharacteristic::Concentricity ||
        c == fir::GdtCharacteristic::Symmetry ||
        c == fir::GdtCharacteristic::ProfileOfLine ||
        c == fir::GdtCharacteristic::ProfileOfSurface) {
        return false;
    }
    if (ft == fir::FeatureType::Unknown) {
        return true; // cannot refute without target feature classification
    }
    return fir::is_feature_of_size(ft);
}

} // namespace

std::vector<fir::VerifyDiagnostic> Y145Validator::validate(const fir::PartSpec& part) const {
    std::vector<fir::VerifyDiagnostic> diags;
    std::set<std::string> defined(part.defined_datums.begin(), part.defined_datums.end());

    // Check defined datum letters for ASME Y14.5 prohibited letters (I, O, Q)
    for (const auto& d : part.defined_datums) {
        if (is_prohibited_datum_letter(d)) {
            diags.push_back({
                "Y145_PROHIBITED_DATUM",
                "Y145_004",
                "y145",
                fir::Severity::Error,
                "Datum letter '" + d + "' is prohibited by ASME Y14.5 (I, O, Q are disallowed).",
                "defined_datums contains '" + d + "'",
                "Reassign datum feature label to a valid ASME Y14.5 letter (excluding I, O, Q).",
                "defined_datums",
                {}
            });
        }
    }

    // Check dimensions for sanity & abstention
    double min_size_tol_mm = 1e9;
    for (size_t i = 0; i < part.dimensions.size(); ++i) {
        const auto& dim = part.dimensions[i];
        std::string fpath = "dimensions[" + std::to_string(i) + "]";

        if (dim.status == fir::SlotStatus::Abstained) {
            diags.push_back({
                "ABSTAIN_DIMENSION",
                "Y145_009",
                "abstention",
                fir::Severity::Critical,
                "Dimension '" + dim.id + "' abstained due to low visual/extraction confidence; human review required.",
                "confidence=" + std::to_string(dim.confidence) + ", raw='" + dim.source_text + "'",
                "Inspect cropped region on print and verify nominal/tolerance manually.",
                fpath,
                dim.crop
            });
            continue;
        }

        if (dim.nominal <= 0.0 && dim.dim_type != fir::DimensionType::Angle) {
            diags.push_back({
                "Y145_NONPOSITIVE_DIM",
                "Y145_008",
                "y145",
                fir::Severity::Error,
                "Dimension '" + dim.id + "' has non-positive nominal value (" + std::to_string(dim.nominal) + ").",
                dim.source_text,
                "Verify extracted nominal value against print.",
                fpath,
                dim.crop
            });
        }

        if (!dim.is_basic && !dim.is_reference) {
            double span_mm = fir::to_mm(std::abs(dim.tol_plus) + std::abs(dim.tol_minus), dim.unit);
            if (dim.tol_plus < 0.0 || dim.tol_minus < 0.0) {
                diags.push_back({
                    "Y145_INVALID_TOL_SIGN",
                    "Y145_008",
                    "y145",
                    fir::Severity::Error,
                    "Dimension '" + dim.id + "' has negative tolerance magnitude.",
                    "tol_plus=" + std::to_string(dim.tol_plus) + ", tol_minus=" + std::to_string(dim.tol_minus),
                    "Store bilateral tolerance magnitudes as non-negative values.",
                    fpath,
                    dim.crop
                });
            } else if (span_mm > 0.0 && span_mm < min_size_tol_mm) {
                min_size_tol_mm = span_mm;
            }
        }
    }

    // Check every GD&T Feature Control Frame
    for (size_t i = 0; i < part.gdt_frames.size(); ++i) {
        const auto& f = part.gdt_frames[i];
        std::string fpath = "gdt_frames[" + std::to_string(i) + "]";

        if (f.status == fir::SlotStatus::Abstained) {
            diags.push_back({
                "ABSTAIN_GDT",
                "Y145_009",
                "abstention",
                fir::Severity::Critical,
                "GD&T frame '" + f.id + "' abstained due to degraded/illegible region; human verification required.",
                "confidence=" + std::to_string(f.confidence) + ", raw='" + f.source_text + "'",
                "Inspect cropped feature control frame and confirm symbol/tolerance/datums.",
                fpath,
                f.crop
            });
            continue;
        }

        // Rule Y145_005a: Positive tolerance value
        if (f.tolerance_val <= 0.0) {
            diags.push_back({
                "Y145_NONPOSITIVE_TOL",
                "Y145_005",
                "y145",
                fir::Severity::Error,
                "GD&T frame '" + f.id + "' (" + fir::to_string(f.characteristic) + ") must have a positive tolerance value.",
                "tolerance_val=" + std::to_string(f.tolerance_val),
                "Specify a strictly positive tolerance zone (> 0).",
                fpath,
                f.crop
            });
        }

        // Rule Y145_001: Form tolerances MUST NOT reference datums
        if (fir::is_form_characteristic(f.characteristic) && !f.datums.empty()) {
            diags.push_back({
                "Y145_FORM_WITH_DATUM",
                "Y145_001",
                "y145",
                fir::Severity::Error,
                "Form tolerance '" + fir::to_string(f.characteristic) + "' on '" + f.id + "' illegally references datum(s).",
                "source='" + f.source_text + "', datum_count=" + std::to_string(f.datums.size()),
                "Remove datum reference(s) for form control, or change characteristic to an orientation/profile control.",
                fpath,
                f.crop
            });
        }

        // Rule Y145_002: Orientation, Runout, Position MUST reference >= 1 datum
        if ((fir::is_orientation_characteristic(f.characteristic) ||
             fir::is_runout_characteristic(f.characteristic) ||
             f.characteristic == fir::GdtCharacteristic::Position) &&
            f.datums.empty()) {
            diags.push_back({
                "Y145_MISSING_REQUIRED_DATUM",
                "Y145_002",
                "y145",
                fir::Severity::Error,
                "Characteristic '" + fir::to_string(f.characteristic) + "' on '" + f.id + "' requires at least one datum reference.",
                "source='" + f.source_text + "'",
                "Add a valid primary datum reference (e.g., | A |) to the feature control frame.",
                fpath,
                f.crop
            });
        }

        // Rule Y145_003: MMC/LMC legality
        if (f.material_condition != fir::MaterialCondition::RFS &&
            !supports_material_condition(f.characteristic, f.target_feature_type)) {
            diags.push_back({
                "Y145_ILLEGAL_MATERIAL_MODIFIER",
                "Y145_003",
                "y145",
                fir::Severity::Error,
                "Modifier '" + fir::to_string(f.material_condition) + "' is illegal for '" +
                    fir::to_string(f.characteristic) + "' on feature type '" +
                    fir::to_string(f.target_feature_type) + "' (" + f.id + ").",
                "source='" + f.source_text + "'",
                "Remove MMC/LMC modifier (use RFS) or apply only to a valid Feature of Size.",
                fpath,
                f.crop
            });
        }

        // Rule Y145_005b: Diameter zone symbol legality
        if (f.diameter_zone && !supports_diameter_zone(f.characteristic)) {
            diags.push_back({
                "Y145_ILLEGAL_DIAMETER_ZONE",
                "Y145_005",
                "y145",
                fir::Severity::Error,
                "Cylindrical tolerance zone (Ø) is illegal for '" + fir::to_string(f.characteristic) + "' on '" + f.id + "'.",
                "source='" + f.source_text + "'",
                "Remove the Ø symbol from the tolerance compartment.",
                fpath,
                f.crop
            });
        }

        // Rule Y145_004: Datum validity, duplicates, undefined datums, max 3 primary-secondary-tertiary
        std::set<std::string> seen_datums;
        if (f.datums.size() > 3) {
            diags.push_back({
                "Y145_TOO_MANY_DATUMS",
                "Y145_004",
                "y145",
                fir::Severity::Error,
                "GD&T frame '" + f.id + "' references " + std::to_string(f.datums.size()) + " datums (max 3 per DRF).",
                "source='" + f.source_text + "'",
                "Constrain datum reference frame to primary, secondary, and tertiary datums.",
                fpath,
                f.crop
            });
        }
        for (const auto& dr : f.datums) {
            if (is_prohibited_datum_letter(dr.label)) {
                diags.push_back({
                    "Y145_PROHIBITED_DATUM",
                    "Y145_004",
                    "y145",
                    fir::Severity::Error,
                    "GD&T frame '" + f.id + "' uses prohibited datum letter '" + dr.label + "'.",
                    "source='" + f.source_text + "'",
                    "Replace datum letter '" + dr.label + "' (I, O, Q disallowed by ASME Y14.5).",
                    fpath,
                    f.crop
                });
            }
            if (!seen_datums.insert(dr.label).second) {
                diags.push_back({
                    "Y145_DUPLICATE_DATUM",
                    "Y145_004",
                    "y145",
                    fir::Severity::Error,
                    "GD&T frame '" + f.id + "' repeats datum '" + dr.label + "' in the same tier.",
                    "source='" + f.source_text + "'",
                    "Remove duplicate datum reference '" + dr.label + "'.",
                    fpath,
                    f.crop
                });
            }
            if (!defined.empty() && defined.find(dr.label) == defined.end()) {
                diags.push_back({
                    "Y145_UNDEFINED_DATUM",
                    "Y145_004",
                    "y145",
                    fir::Severity::Error,
                    "GD&T frame '" + f.id + "' references datum '" + dr.label + "' which is not defined on the drawing.",
                    "defined_datums missing '" + dr.label + "', source='" + f.source_text + "'",
                    "Define datum feature symbol '" + dr.label + "' on the drawing or correct the FCF.",
                    fpath,
                    f.crop
                });
            }
        }

        // Rule Y145_006: Composite FCF refinement inequality
        if (f.is_composite) {
            if (f.lower_tier_tolerance <= 0.0 || f.lower_tier_tolerance >= f.tolerance_val) {
                diags.push_back({
                    "Y145_COMPOSITE_NOT_TIGHTER",
                    "Y145_006",
                    "y145",
                    fir::Severity::Error,
                    "Composite FCF '" + f.id + "' lower tier (" + std::to_string(f.lower_tier_tolerance) +
                        ") must be strictly tighter than upper tier (" + std::to_string(f.tolerance_val) + ").",
                    "source='" + f.source_text + "'",
                    "Ensure lower-tier FRTZF tolerance is strictly smaller than upper-tier PLTZF tolerance.",
                    fpath,
                    f.crop
                });
            }
            if (f.lower_tier_datums.size() > f.datums.size()) {
                diags.push_back({
                    "Y145_COMPOSITE_DATUM_SUPERSET",
                    "Y145_006",
                    "y145",
                    fir::Severity::Error,
                    "Composite FCF '" + f.id + "' lower tier has more datums than upper tier.",
                    "upper=" + std::to_string(f.datums.size()) + ", lower=" + std::to_string(f.lower_tier_datums.size()),
                    "Lower tier of a composite FCF may only repeat a prefix/subset of upper-tier datums.",
                    fpath,
                    f.crop
                });
            } else {
                for (size_t k = 0; k < f.lower_tier_datums.size(); ++k) {
                    if (f.lower_tier_datums[k].label != f.datums[k].label) {
                        diags.push_back({
                            "Y145_COMPOSITE_DATUM_ORDER",
                            "Y145_006",
                            "y145",
                            fir::Severity::Error,
                            "Composite FCF '" + f.id + "' lower tier datum '" + f.lower_tier_datums[k].label +
                                "' violates upper-tier datum precedence ('" + f.datums[k].label + "').",
                            "source='" + f.source_text + "'",
                            "Align lower-tier datum precedence with upper-tier prefix.",
                            fpath,
                            f.crop
                        });
                    }
                }
            }
        }

        // Rule Y145_007: Concentricity / Symmetry removed in ASME Y14.5-2018
        if (part.standard_year == "ASME_Y14.5_2018" &&
            (f.characteristic == fir::GdtCharacteristic::Concentricity ||
             f.characteristic == fir::GdtCharacteristic::Symmetry)) {
            diags.push_back({
                "Y145_2018_REMOVED_SYMBOL",
                "Y145_007",
                "y145",
                fir::Severity::Error,
                "Characteristic '" + fir::to_string(f.characteristic) + "' on '" + f.id +
                    "' was removed in ASME Y14.5-2018.",
                "standard_year=ASME_Y14.5_2018, source='" + f.source_text + "'",
                "Replace with Position, Runout, or Profile of a Surface per ASME Y14.5-2018.",
                fpath,
                f.crop
            });
        }
    }

    // Build lookup map of non-abstained dimensions by ID for Z3 SMT checks
    std::map<std::string, const fir::DimensionCallout*> dim_by_id;
    for (const auto& d : part.dimensions) {
        if (d.status != fir::SlotStatus::Abstained && !d.id.empty()) {
            dim_by_id[d.id] = &d;
        }
    }

    // Rule Y145_010 (Z3 SMT): ASME Y14.5 Rule #1 Envelope — Form tolerance on a targeted Feature of Size
    // must be strictly tighter than its total size tolerance span (tol_plus + tol_minus).
    {
        z3::context ctx;
        for (size_t i = 0; i < part.gdt_frames.size(); ++i) {
            const auto& f = part.gdt_frames[i];
            if (f.status == fir::SlotStatus::Abstained) continue;
            if (!fir::is_form_characteristic(f.characteristic)) continue;
            if (f.target_feature_id.empty()) continue;
            auto it = dim_by_id.find(f.target_feature_id);
            if (it == dim_by_id.end()) continue;
            const auto* d = it->second;
            if (d->is_basic || d->is_reference) continue;

            double form_mm = fir::to_mm(f.tolerance_val, f.unit);
            double size_span_mm = fir::to_mm(d->tol_plus + d->tol_minus, d->unit);
            if (size_span_mm <= 0.0) continue;

            // Z3 formal proof: check if form_tol >= size_span (violating Rule #1 refinement)
            z3::solver s(ctx);
            z3::expr f_val = ctx.real_val(std::to_string(form_mm).c_str());
            z3::expr sz_val = ctx.real_val(std::to_string(size_span_mm).c_str());
            s.add(f_val >= sz_val);
            if (s.check() == z3::sat) {
                std::ostringstream oss;
                oss << std::fixed << std::setprecision(4)
                    << "form_tol=" << form_mm << " mm >= size_span=" << size_span_mm << " mm (dim '" << d->id << "')";
                diags.push_back({
                    "Y145_RULE1_FORM_EXCEEDS_SIZE",
                    "Y145_010",
                    "y145",
                    fir::Severity::Error,
                    "Form control '" + f.id + "' (" + fir::to_string(f.characteristic) +
                        ") violates ASME Y14.5 Rule #1: form zone is not tighter than target size tolerance span.",
                    "Z3 SMT proof: " + oss.str(),
                    "Tighten form tolerance strictly below total size tolerance span (" + std::to_string(size_span_mm) + " mm).",
                    "gdt_frames[" + std::to_string(i) + "]",
                    f.crop
                });
            }
        }
    }

    // Rule Y145_011 (Z3 SMT): 1D Dimensional Chain Nominal Closure & Worst-Case Over-Constraint Proof
    if (!part.dimension_chains.empty()) {
        z3::context ctx;
        for (size_t ci = 0; ci < part.dimension_chains.size(); ++ci) {
            const auto& ch = part.dimension_chains[ci];
            auto cit = dim_by_id.find(ch.closing_dim_id);
            if (cit == dim_by_id.end() || ch.members.empty()) continue;
            const auto* close_d = cit->second;

            bool all_found = true;
            double nom_sum = 0.0;
            z3::solver s(ctx);
            z3::expr sum_expr = ctx.real_val(0);
            std::vector<std::pair<std::string, z3::expr>> vars;

            for (const auto& m : ch.members) {
                auto mit = dim_by_id.find(m.dim_id);
                if (mit == dim_by_id.end()) {
                    all_found = false;
                    break;
                }
                const auto* md = mit->second;
                double nom = fir::to_mm(md->nominal, md->unit);
                double lo = nom - fir::to_mm(md->tol_minus, md->unit);
                double hi = nom + fir::to_mm(md->tol_plus, md->unit);
                nom_sum += m.sign * nom;

                z3::expr x = ctx.real_const(("x_" + m.dim_id).c_str());
                s.add(x >= ctx.real_val(std::to_string(lo).c_str()));
                s.add(x <= ctx.real_val(std::to_string(hi).c_str()));
                sum_expr = (m.sign >= 0) ? (sum_expr + x) : (sum_expr - x);
                vars.push_back({m.dim_id, x});
            }
            if (!all_found) continue;

            double c_nom = fir::to_mm(close_d->nominal, close_d->unit);
            double c_lo = c_nom - fir::to_mm(close_d->tol_minus, close_d->unit);
            double c_hi = c_nom + fir::to_mm(close_d->tol_plus, close_d->unit);

            // Check 1: Nominal algebraic contradiction
            if (std::abs(nom_sum - c_nom) > 1e-3) {
                std::ostringstream oss;
                oss << std::fixed << std::setprecision(4)
                    << "sum(member nominals)=" << nom_sum << " mm != closing '" << close_d->id << "'=" << c_nom << " mm";
                diags.push_back({
                    "Y145_CHAIN_NOMINAL_CONTRADICTION",
                    "Y145_011",
                    "y145",
                    fir::Severity::Error,
                    "1D dimension chain '" + ch.id + "' has contradictory nominals (does not algebraically close).",
                    oss.str(),
                    "Correct nominal dimension values or mark one redundant member as reference '(REF)'.",
                    "dimension_chains[" + std::to_string(ci) + "]",
                    {}
                });
                continue;
            }

            // Check 2: Z3 SMT proof of worst-case over-constraint (can valid in-tolerance members violate closing dim?)
            z3::expr clo_e = ctx.real_val(std::to_string(c_lo - 1e-6).c_str());
            z3::expr chi_e = ctx.real_val(std::to_string(c_hi + 1e-6).c_str());
            s.add(sum_expr < clo_e || sum_expr > chi_e);
            if (s.check() == z3::sat) {
                z3::model mdl = s.get_model();
                std::ostringstream wit;
                wit << "Z3 witness: ";
                for (size_t k = 0; k < vars.size(); ++k) {
                    if (k > 0) wit << ", ";
                    wit << vars[k].first << "=" << mdl.eval(vars[k].second, true).get_decimal_string(4);
                }
                wit << " -> sum=" << mdl.eval(sum_expr, true).get_decimal_string(4)
                    << " mm outside [" << c_lo << ", " << c_hi << "] mm";
                diags.push_back({
                    "Y145_CHAIN_OVERCONSTRAINED",
                    "Y145_011",
                    "y145",
                    fir::Severity::Error,
                    "1D dimension chain '" + ch.id + "' is over-constrained: in-tolerance member dims violate closing tolerance '" +
                        close_d->id + "'.",
                    wit.str(),
                    "Mark closing dimension as reference '(REF)', tighten member tolerances, or use datum/baseline dimensioning.",
                    "dimension_chains[" + std::to_string(ci) + "]",
                    {}
                });
            }
        }
    }

    return diags;
}

} // namespace printguard
