#include "brick_catalog.hpp"

#include <algorithm>

namespace forge_ecs {

namespace {

CatalogBrick make_brick(
    const std::string& sku,
    const std::string& vendor,
    const std::string& name,
    fir::BrickClass bc,
    double fx,
    double fy,
    double hz,
    double clearance,
    double floor_load,
    double power_kva,
    double air_cfm,
    double capex,
    double lt_mean,
    double lt_std,
    double mtbf,
    double mttr,
    double opex_hr,
    double speed_mult,
    double tol_mm,
    double supply_kva = 0.0,
    int buf_cap = 0,
    bool rework = false,
    bool npi = false,
    int batch_sz = 1,
    double max_batch_wait = 0.0) {
    CatalogBrick cb;
    cb.spec.sku = sku;
    cb.spec.brick_class = bc;
    cb.spec.footprint_x_m = fx;
    cb.spec.footprint_y_m = fy;
    cb.spec.power_kva = power_kva;
    cb.spec.capex_usd = capex;
    cb.spec.lead_time_weeks_mean = lt_mean;
    cb.spec.mtbf_hours = mtbf;
    cb.spec.mttr_hours = mttr;
    cb.spec.hourly_opex_usd = opex_hr;
    cb.vendor = vendor;
    cb.display_name = name;
    cb.height_m = hz;
    cb.clearance_m = clearance;
    cb.floor_load_kg_m2 = floor_load;
    cb.compressed_air_cfm = air_cfm;
    cb.lead_time_weeks_std = lt_std;
    cb.speed_multiplier = speed_mult;
    cb.max_tol_capability_mm = tol_mm;
    cb.power_supply_kva = supply_kva;
    cb.buffer_capacity_parts = buf_cap;
    cb.batch_size = batch_sz;
    cb.max_batch_wait_min = max_batch_wait;
    cb.supports_rework = rework;
    cb.supports_npi = npi;
    return cb;
}

} // namespace

BrickCatalog::BrickCatalog() {
    // 24 parametric aerospace/defense manufacturing bricks grounded in public OEM datasheet ranges.
    bricks_ = {
        // --- 3-Axis & 5-Axis Machining ---
        make_brick("HAAS_VF4SS", "Haas", "Haas VF-4SS 3-Axis VMC", fir::BrickClass::VMC_3Axis,
                   3.2, 2.5, 2.7, 0.9, 1150.0, 28.0, 9.0, 125000.0, 6.0, 1.5, 420.0, 4.5, 42.0, 1.0, 0.025),
        make_brick("MAKINO_PS105", "Makino", "Makino PS105 High-Speed 3-Axis VMC", fir::BrickClass::VMC_3Axis,
                   3.1, 2.8, 2.9, 0.9, 1300.0, 35.0, 11.0, 240000.0, 14.0, 3.0, 680.0, 3.5, 48.0, 1.35, 0.012),
        make_brick("HAAS_UMC750", "Haas", "Haas UMC-750 5-Axis Universal", fir::BrickClass::HMC_5Axis,
                   4.2, 3.1, 3.0, 1.0, 1450.0, 34.0, 12.0, 265000.0, 10.0, 2.5, 380.0, 5.5, 58.0, 1.0, 0.015),
        make_brick("DMG_DMU50_3G", "DMG MORI", "DMG MORI DMU 50 3rd Gen 5-Axis", fir::BrickClass::HMC_5Axis,
                   3.8, 3.2, 2.9, 1.0, 1550.0, 42.0, 14.0, 440000.0, 18.0, 4.0, 640.0, 4.0, 68.0, 1.35, 0.008),
        make_brick("DMG_NHX5000_PC", "DMG MORI", "DMG MORI NHX 5000 + Pallet Pool", fir::BrickClass::HMC_5Axis,
                   6.5, 4.2, 3.2, 1.1, 1850.0, 58.0, 18.0, 690000.0, 24.0, 5.0, 780.0, 4.5, 76.0, 1.75, 0.006),
        make_brick("MAZAK_INTEGREX_I200S", "Mazak", "Mazak Integrex i-200S Turn-Mill", fir::BrickClass::TurnMill_Cell,
                   4.8, 2.9, 2.8, 1.0, 1650.0, 52.0, 15.0, 560000.0, 20.0, 4.0, 620.0, 4.5, 72.0, 1.4, 0.008),
        make_brick("DMG_NTX1000", "DMG MORI", "DMG MORI NTX 1000 Turn-Mill", fir::BrickClass::TurnMill_Cell,
                   4.4, 2.7, 2.7, 1.0, 1550.0, 46.0, 14.0, 495000.0, 18.0, 3.5, 650.0, 4.0, 66.0, 1.25, 0.008),

        // --- Robotics / Automation ---
        make_brick("FANUC_M10ID12", "FANUC", "FANUC M-10iD/12 Machine-Tending Cell", fir::BrickClass::Fanuc_S,
                   1.8, 1.8, 2.2, 0.6, 450.0, 4.5, 3.0, 85000.0, 8.0, 1.5, 1800.0, 2.0, 12.0, 1.0, 0.05),
        make_brick("FANUC_M710IC50", "FANUC", "FANUC M-710iC/50 Medium Palletizer", fir::BrickClass::Fanuc_M,
                   2.4, 2.4, 2.6, 0.8, 650.0, 8.0, 4.0, 135000.0, 10.0, 2.0, 1600.0, 2.5, 16.0, 1.15, 0.05),
        make_brick("FANUC_M2000IA", "FANUC", "FANUC M-2000iA/900L Heavy Gantry", fir::BrickClass::Fanuc_L,
                   4.0, 4.0, 3.8, 1.2, 1950.0, 22.0, 6.0, 310000.0, 16.0, 3.5, 1400.0, 3.5, 28.0, 1.3, 0.10),

        // --- Metrology & NDT ---
        make_brick("ZEISS_CONTURA_G2", "ZEISS", "ZEISS Contura Coordinate Measuring Machine", fir::BrickClass::CMM_Cell,
                   3.0, 2.6, 2.8, 0.9, 950.0, 6.0, 8.0, 195000.0, 12.0, 2.0, 950.0, 3.0, 38.0, 1.0, 0.002),
        make_brick("ZEISS_PRISMO_ULTRA", "ZEISS", "ZEISS Prismo Ultra Aerospace CMM", fir::BrickClass::CMM_Cell,
                   3.6, 3.0, 3.0, 1.0, 1250.0, 8.5, 10.0, 340000.0, 18.0, 3.0, 1100.0, 3.0, 46.0, 1.45, 0.001),
        make_brick("NIKON_XTH225_CT", "Nikon", "Nikon XT H 225 Industrial CT / NDT Cell", fir::BrickClass::CT_Scanner,
                   3.2, 2.2, 2.5, 0.9, 1800.0, 15.0, 2.0, 480000.0, 20.0, 4.0, 720.0, 6.0, 62.0, 1.0, 0.010,
                   0.0, 0, false, false, 4, 60.0),

        // --- Joining, Additive, Casting & Thermal ---
        make_brick("LINCOLN_PW_WELDCELL", "Lincoln Electric", "Lincoln PowerWave AWS D17.1 Robotic Weld Cell", fir::BrickClass::Weld_Cell,
                   4.5, 3.5, 2.8, 1.1, 900.0, 45.0, 12.0, 290000.0, 14.0, 3.0, 520.0, 4.0, 55.0, 1.0, 0.10),
        make_brick("EOS_M290_LPBF", "EOS", "EOS M 290 Metal/Polymer PBF AM System", fir::BrickClass::LPBF_Printer,
                   3.5, 2.8, 2.6, 1.0, 1200.0, 32.0, 10.0, 650000.0, 22.0, 4.5, 410.0, 8.0, 85.0, 1.0, 0.08),
        make_brick("MELTIO_DED_CELL", "Meltio", "Meltio M600 Wire-Laser DED Cell", fir::BrickClass::DED_Cell,
                   3.2, 2.6, 2.5, 0.9, 1100.0, 26.0, 8.0, 380000.0, 16.0, 3.5, 450.0, 6.0, 64.0, 1.0, 0.15),
        make_brick("INDUCTO_SANDCAST_500", "Inductotherm", "Inductotherm 500kg Induction Sand-Cast Cell", fir::BrickClass::SandCast_Furnace,
                   6.0, 5.0, 4.0, 1.5, 2400.0, 180.0, 20.0, 780000.0, 28.0, 6.0, 480.0, 10.0, 110.0, 1.0, 0.50,
                   0.0, 0, false, false, 6, 90.0),
        make_brick("SECO_VAC_HT_OVEN", "Seco/Warwick", "Seco/Warwick NADCAP Vacuum Heat-Treat Furnace", fir::BrickClass::HeatTreat_Oven,
                   4.6, 3.4, 3.0, 1.2, 1650.0, 95.0, 10.0, 420000.0, 22.0, 4.5, 820.0, 6.0, 68.0, 1.0, 0.05,
                   0.0, 0, false, false, 8, 120.0),

        // --- Hadrian-Inspired Flow-Protection & Utility Bricks ---
        make_brick("FORGE_REWORK_OFFRAMP", "Forge Systems", "Dedicated Rework Freeway Off-Ramp & MRB Cell", fir::BrickClass::Rework_OffRamp,
                   4.0, 3.2, 2.7, 1.0, 1200.0, 26.0, 10.0, 245000.0, 8.0, 1.5, 700.0, 3.0, 54.0, 1.2, 0.010, 0.0, 0, true, false),
        make_brick("FORGE_NPI_FASTLINE", "Forge Systems", "Physically Isolated NPI Fast-Line Prototype Cell", fir::BrickClass::NPI_FastLine,
                   5.5, 3.6, 2.9, 1.1, 1400.0, 40.0, 14.0, 410000.0, 10.0, 2.0, 680.0, 3.5, 78.0, 1.25, 0.008, 0.0, 0, false, true),
        make_brick("EATON_480V_BUS_500KVA", "Eaton", "480V 3-Phase Industrial Power Drop (500 kVA)", fir::BrickClass::Power_Drop,
                   2.0, 1.5, 2.4, 1.0, 900.0, 0.0, 0.0, 65000.0, 8.0, 2.0, 8760.0, 2.0, 4.0, 1.0, 1.0, 500.0, 0),
        make_brick("EATON_480V_BUS_1200KVA", "Eaton", "480V 3-Phase Substation Drop (1200 kVA)", fir::BrickClass::Power_Drop,
                   3.2, 2.2, 2.8, 1.2, 1400.0, 0.0, 0.0, 145000.0, 16.0, 4.0, 8760.0, 4.0, 8.0, 1.0, 1.0, 1200.0, 0),
        make_brick("FORGE_OP_BENCH_FIN", "Forge Systems", "Deburr / Wash / Anodize-Prep / QC Bench", fir::BrickClass::Operator_Station,
                   3.0, 2.0, 2.2, 0.8, 500.0, 12.0, 10.0, 75000.0, 4.0, 1.0, 2200.0, 1.5, 45.0, 1.0, 0.05),
        make_brick("KARDEX_ASRS_BUFFER", "Kardex", "Automated AS/RS WIP Buffer Rack (240 totes)", fir::BrickClass::Buffer_Rack,
                   4.0, 2.2, 4.5, 1.0, 1750.0, 8.0, 2.0, 115000.0, 10.0, 2.0, 2400.0, 2.0, 10.0, 1.0, 1.0, 0.0, 240),
    };
}

std::optional<CatalogBrick> BrickCatalog::find_by_sku(const std::string& sku) const {
    for (const auto& b : bricks_) {
        if (b.spec.sku == sku) return b;
    }
    return std::nullopt;
}

CatalogBrick BrickCatalog::default_for_class(fir::BrickClass bc) const {
    for (const auto& b : bricks_) {
        if (b.spec.brick_class == bc) return b;
    }
    return bricks_.front();
}

std::vector<CatalogBrick> BrickCatalog::by_class(fir::BrickClass bc) const {
    std::vector<CatalogBrick> out;
    for (const auto& b : bricks_) {
        if (b.spec.brick_class == bc) out.push_back(b);
    }
    return out;
}

} // namespace forge_ecs
