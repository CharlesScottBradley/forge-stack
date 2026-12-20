// forge-view: 120 FPS C++20 SDL2 Interactive Factory Sandbox over ForgeECS & F-IR.
// Controls:
//   [1] 10-Machine Outage   [2] 2x Demand Surge   [3] Vendor Defect Storm   [0] Baseline
//   [R] Live <2s Crisis Re-Optimize   [U] Export OpenUSD (.usda)   [SPACE] Pause   [ESC] Quit
//   Mouse Drag: Pan   Mouse Wheel: Zoom
// Headless CI mode: ./build/forge_view --factory <json> --headless-snapshot <out.bmp>

#include "brick_catalog.hpp"
#include "fir/json_io.hpp"
#include "soa_des_engine.hpp"
#include "spatial_checker.hpp"
#include "usd_exporter.hpp"

#include <SDL.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>
#include <vector>

using json = nlohmann::json;

namespace {

// Minimal 5x7 crisp vector-block bitmap font for HUD (zero SDL_ttf/external font dependency)
struct Glyph5x7 {
    char ch;
    uint8_t rows[7];
};

const Glyph5x7 kFont[] = {
    {'0', {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}},
    {'1', {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'2', {0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F}},
    {'3', {0x1F, 0x02, 0x04, 0x06, 0x01, 0x11, 0x0E}},
    {'4', {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}},
    {'5', {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},
    {'6', {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}},
    {'7', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
    {'8', {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}},
    {'9', {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}},
    {'A', {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    {'B', {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}},
    {'C', {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}},
    {'D', {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C}},
    {'E', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}},
    {'F', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},
    {'G', {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}},
    {'H', {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    {'I', {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'J', {0x07, 0x02, 0x02, 0x02, 0x12, 0x12, 0x0C}},
    {'K', {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}},
    {'L', {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},
    {'M', {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}},
    {'N', {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}},
    {'O', {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
    {'P', {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}},
    {'Q', {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}},
    {'R', {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}},
    {'S', {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}},
    {'T', {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
    {'U', {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
    {'V', {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}},
    {'W', {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11}},
    {'X', {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}},
    {'Y', {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}},
    {'Z', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}},
    {'.', {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C}},
    {',', {0x00, 0x00, 0x00, 0x00, 0x04, 0x04, 0x08}},
    {':', {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00}},
    {'-', {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}},
    {'/', {0x01, 0x02, 0x02, 0x04, 0x08, 0x08, 0x10}},
    {'%', {0x19, 0x19, 0x02, 0x04, 0x08, 0x13, 0x13}},
    {'$', {0x04, 0x0F, 0x14, 0x0E, 0x05, 0x1E, 0x04}},
    {'[', {0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E}},
    {']', {0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E}},
    {'(', {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02}},
    {')', {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08}},
    {'=', {0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00}},
    {'|', {0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
    {'_', {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F}},
    {'+', {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00}},
};

void draw_text(SDL_Renderer* ren, int x, int y, const std::string& text, int scale, SDL_Color col) {
    SDL_SetRenderDrawColor(ren, col.r, col.g, col.b, col.a);
    int cx = x;
    for (char raw : text) {
        char c = static_cast<char>(std::toupper(static_cast<unsigned char>(raw)));
        if (c == ' ') {
            cx += 6 * scale;
            continue;
        }
        const Glyph5x7* g = nullptr;
        for (const auto& entry : kFont) {
            if (entry.ch == c) {
                g = &entry;
                break;
            }
        }
        if (g) {
            for (int r = 0; r < 7; ++r) {
                for (int bit = 0; bit < 5; ++bit) {
                    if (g->rows[r] & (1 << (4 - bit))) {
                        SDL_Rect px{cx + bit * scale, y + r * scale, scale, scale};
                        SDL_RenderFillRect(ren, &px);
                    }
                }
            }
        }
        cx += 6 * scale;
    }
}

SDL_Color brick_color(fir::BrickClass bc, bool is_npi, bool is_rew, double util) {
    if (util > 0.88) return SDL_Color{235, 64, 52, 255};
    if (is_npi || bc == fir::BrickClass::NPI_FastLine) return SDL_Color{45, 195, 240, 255};
    if (is_rew || bc == fir::BrickClass::Rework_OffRamp) return SDL_Color{245, 165, 36, 255};
    switch (bc) {
        case fir::BrickClass::VMC_3Axis:
        case fir::BrickClass::HMC_5Axis:
        case fir::BrickClass::TurnMill_Cell: return SDL_Color{62, 134, 214, 255};
        case fir::BrickClass::CMM_Cell:
        case fir::BrickClass::CT_Scanner: return SDL_Color{64, 196, 112, 255};
        case fir::BrickClass::LPBF_Printer:
        case fir::BrickClass::DED_Cell: return SDL_Color{156, 92, 224, 255};
        case fir::BrickClass::Power_Drop: return SDL_Color{212, 66, 66, 255};
        case fir::BrickClass::Buffer_Rack: return SDL_Color{136, 146, 160, 255};
        default: return SDL_Color{96, 145, 168, 255};
    }
}

struct FlowToken {
    double x0, y0, x1, y1;
    double phase;
    double speed;
    bool is_npi;
};

void build_default_demo(
    const forge_ecs::BrickCatalog& cat,
    fir::FactoryGraph& fg,
    std::vector<forge_ecs::PartDemand>& dems) {
    fg.factory_id = "FORGE_DEFENSE_PLANT_ALPHA";
    fg.shell_x_m = 100.0;
    fg.shell_y_m = 100.0;
    auto add_n = [&](const std::string& pfx, const std::string& sku, fir::BrickClass bc, int n, bool npi = false, bool rew = false) {
        for (int i = 1; i <= n; ++i)
            fg.bricks.push_back({pfx + "_" + std::to_string(i), sku, bc, 0, 0, 0, npi, rew});
    };
    add_n("HMC", "DMG_DMU50_3G", fir::BrickClass::HMC_5Axis, 10);
    add_n("LPBF", "EOS_M290_LPBF", fir::BrickClass::LPBF_Printer, 3);
    add_n("OP", "FORGE_OP_BENCH_FIN", fir::BrickClass::Operator_Station, 6);
    add_n("CMM", "ZEISS_CONTURA_G2", fir::BrickClass::CMM_Cell, 4);
    add_n("REW", "FORGE_REWORK_OFFRAMP", fir::BrickClass::Rework_OffRamp, 2, false, true);
    add_n("NPI", "FORGE_NPI_FASTLINE", fir::BrickClass::NPI_FastLine, 2, true, false);
    add_n("BUF", "KARDEX_ASRS_BUFFER", fir::BrickClass::Buffer_Rack, 2);
    add_n("PWR", "EATON_480V_BUS_1200KVA", fir::BrickClass::Power_Drop, 1);

    fir::ProcessDAG d1;
    d1.part_id = "DEVCOM_13122514";
    d1.nodes = {
        {"OP10", 10, fir::ProcessType::Machining5Axis, fir::BrickClass::HMC_5Axis, 0.02, 24.0, 20.0, false, "", ""},
        {"OP20", 20, fir::ProcessType::DeburrWash, fir::BrickClass::Operator_Station, 0.05, 8.0, 5.0, false, "", ""},
        {"OP30", 30, fir::ProcessType::CMM_Inspection, fir::BrickClass::CMM_Cell, 0.01, 10.0, 5.0, false, "", ""},
    };
    d1.edges = {{"OP10", "OP20"}, {"OP20", "OP30"}};

    fir::ProcessDAG d2;
    d2.part_id = "DEVCOM_13122516_AM";
    d2.nodes = {
        {"OP10", 10, fir::ProcessType::MetalAM_LPBF, fir::BrickClass::LPBF_Printer, 0.08, 36.0, 20.0, false, "", ""},
        {"OP20", 20, fir::ProcessType::DeburrWash, fir::BrickClass::Operator_Station, 0.05, 10.0, 5.0, false, "", ""},
        {"OP30", 30, fir::ProcessType::CMM_Inspection, fir::BrickClass::CMM_Cell, 0.02, 10.0, 5.0, false, "", ""},
    };
    d2.edges = {{"OP10", "OP20"}, {"OP20", "OP30"}};

    fg.target_parts = {d1, d2};
    fg = forge_ecs::pack_factory_floor(fg, cat);
    dems = {
        {"DEVCOM_13122514", 8500, 96.0, 42.0, 150.0, 180.0, 0.05, 0.008, false},
        {"DEVCOM_13122516_AM", 2400, 120.0, 32.0, 130.0, 140.0, 0.06, 0.010, false},
        {"DEVCOM_13122514", 450, 36.0, 55.0, 260.0, 210.0, 0.07, 0.010, true},
    };
}

std::vector<FlowToken> build_flow_tokens(const fir::FactoryGraph& fg) {
    std::map<fir::BrickClass, std::vector<std::pair<double, double>>> locs;
    for (const auto& b : fg.bricks) locs[b.brick_class].push_back({b.x_m, b.y_m});
    std::vector<FlowToken> toks;
    int idx = 0;
    for (const auto& dag : fg.target_parts) {
        for (size_t i = 0; i + 1 < dag.nodes.size(); ++i) {
            const auto& a = locs[dag.nodes[i].required_brick];
            const auto& b = locs[dag.nodes[i + 1].required_brick];
            if (a.empty() || b.empty()) continue;
            for (int k = 0; k < 4; ++k) {
                auto pa = a[(idx + k) % a.size()];
                auto pb = b[(idx + k) % b.size()];
                toks.push_back({pa.first, pa.second, pb.first, pb.second, 0.25 * k, 0.22 + 0.04 * (k % 3), false});
            }
            idx++;
        }
    }
    return toks;
}

void render_scene(
    SDL_Renderer* ren,
    int win_w,
    int win_h,
    const fir::FactoryGraph& fg,
    const forge_ecs::BrickCatalog& cat,
    const forge_ecs::SimResult& sim,
    const forge_ecs::CrisisSpec& crisis,
    const std::vector<FlowToken>& tokens,
    double anim_time,
    double cam_x,
    double cam_y,
    double zoom,
    const std::string& status_msg,
    int selected_idx,
    double baseline_otd,
    const std::string& delta_banner) {
    // Dark industrial background
    SDL_SetRenderDrawColor(ren, 15, 18, 24, 255);
    SDL_RenderClear(ren);

    const int hud_h = 84;
    const int view_h = win_h - hud_h;
    auto world_to_screen = [&](double wx, double wy) -> std::pair<int, int> {
        double sx = (wx - cam_x) * zoom + win_w * 0.5;
        double sy = (wy - cam_y) * zoom + hud_h + view_h * 0.5;
        return {static_cast<int>(sx), static_cast<int>(sy)};
    };

    // Factory floor slab rectangle
    auto [fx0, fy0] = world_to_screen(0.0, 0.0);
    auto [fx1, fy1] = world_to_screen(fg.shell_x_m, fg.shell_y_m);
    SDL_Rect floor_rect{fx0, fy0, fx1 - fx0, fy1 - fy0};
    SDL_SetRenderDrawColor(ren, 26, 31, 40, 255);
    SDL_RenderFillRect(ren, &floor_rect);
    SDL_SetRenderDrawColor(ren, 72, 86, 108, 255);
    SDL_RenderDrawRect(ren, &floor_rect);

    // 10m floor grid
    SDL_SetRenderDrawColor(ren, 36, 43, 56, 255);
    for (double gx = 10.0; gx < fg.shell_x_m; gx += 10.0) {
        auto [x0, y0] = world_to_screen(gx, 0.0);
        auto [x1, y1] = world_to_screen(gx, fg.shell_y_m);
        SDL_RenderDrawLine(ren, x0, y0, x1, y1);
    }
    for (double gy = 10.0; gy < fg.shell_y_m; gy += 10.0) {
        auto [x0, y0] = world_to_screen(0.0, gy);
        auto [x1, y1] = world_to_screen(fg.shell_x_m, gy);
        SDL_RenderDrawLine(ren, x0, y0, x1, y1);
    }

    // NPI isolation lane highlight strip at top of shell
    auto [nx0, ny0] = world_to_screen(1.0, std::max(0.0, fg.shell_y_m - 12.5));
    auto [nx1, ny1] = world_to_screen(fg.shell_x_m - 1.0, fg.shell_y_m - 1.0);
    SDL_Rect npi_zone{nx0, ny0, nx1 - nx0, ny1 - ny0};
    SDL_SetRenderDrawColor(ren, 22, 46, 58, 255);
    SDL_RenderFillRect(ren, &npi_zone);
    draw_text(ren, nx0 + 6, ny0 + 4, "NPI FAST-LINE ISOLATED CORRIDOR", 1, SDL_Color{90, 210, 245, 255});

    // Flow lines & animated WIP tokens
    for (const auto& tk : tokens) {
        auto [ax, ay] = world_to_screen(tk.x0, tk.y0);
        auto [bx, by] = world_to_screen(tk.x1, tk.y1);
        SDL_SetRenderDrawColor(ren, 48, 62, 82, 255);
        SDL_RenderDrawLine(ren, ax, ay, bx, by);

        double u = std::fmod(tk.phase + anim_time * tk.speed, 1.0);
        auto [px, py] = world_to_screen(tk.x0 + (tk.x1 - tk.x0) * u, tk.y0 + (tk.y1 - tk.y0) * u);
        SDL_SetRenderDrawColor(ren, 120, 245, 195, 255);
        SDL_Rect dot{px - 2, py - 2, 5, 5};
        SDL_RenderFillRect(ren, &dot);
    }

    // Map station utilizations & stats
    std::map<std::string, const forge_ecs::StationStats*> stat_map;
    for (const auto& s : sim.stations) stat_map[s.instance_id] = &s;

    // Render OEM LEGO bricks
    for (size_t bi = 0; bi < fg.bricks.size(); ++bi) {
        const auto& pb = fg.bricks[bi];
        auto opt = cat.find_by_sku(pb.sku);
        forge_ecs::CatalogBrick cb = opt.has_value() ? *opt : cat.default_for_class(pb.brick_class);
        double u = stat_map.count(pb.instance_id) ? stat_map[pb.instance_id]->utilization : 0.0;
        SDL_Color col = brick_color(pb.brick_class, pb.is_npi_fastline, pb.is_rework_offramp, u);

        auto [bx0, by0] = world_to_screen(pb.x_m - cb.spec.footprint_x_m * 0.5, pb.y_m - cb.spec.footprint_y_m * 0.5);
        auto [bx1, by1] = world_to_screen(pb.x_m + cb.spec.footprint_x_m * 0.5, pb.y_m + cb.spec.footprint_y_m * 0.5);
        SDL_Rect r{bx0, by0, std::max(4, bx1 - bx0), std::max(4, by1 - by0)};

        SDL_SetRenderDrawColor(ren, col.r, col.g, col.b, 255);
        SDL_RenderFillRect(ren, &r);
        if (static_cast<int>(bi) == selected_idx) {
            SDL_SetRenderDrawColor(ren, 255, 224, 72, 255);
            SDL_Rect outer{r.x - 2, r.y - 2, r.w + 4, r.h + 4};
            SDL_RenderDrawRect(ren, &outer);
            SDL_RenderDrawRect(ren, &r);
        } else {
            SDL_SetRenderDrawColor(ren, 235, 240, 248, 255);
            SDL_RenderDrawRect(ren, &r);
        }

        // Utilization fill bar at bottom of brick
        if (r.w >= 10 && r.h >= 10 && pb.brick_class != fir::BrickClass::Power_Drop) {
            int bar_w = static_cast<int>(std::clamp(u, 0.0, 1.0) * (r.w - 4));
            SDL_Rect bar{r.x + 2, r.y + r.h - 5, bar_w, 3};
            SDL_SetRenderDrawColor(ren, 255, 245, 140, 255);
            SDL_RenderFillRect(ren, &bar);
        }
    }

    // Clickable Station Inspector Panel (bottom-right overlay)
    if (selected_idx >= 0 && selected_idx < static_cast<int>(fg.bricks.size())) {
        const auto& pb = fg.bricks[static_cast<size_t>(selected_idx)];
        auto opt = cat.find_by_sku(pb.sku);
        forge_ecs::CatalogBrick cb = opt.has_value() ? *opt : cat.default_for_class(pb.brick_class);
        const forge_ecs::StationStats* ss = stat_map.count(pb.instance_id) ? stat_map[pb.instance_id] : nullptr;

        int pw = 370, ph = 148;
        int px = win_w - pw - 16, py = win_h - ph - 16;
        SDL_Rect panel{px, py, pw, ph};
        SDL_SetRenderDrawColor(ren, 16, 22, 33, 245);
        SDL_RenderFillRect(ren, &panel);
        SDL_SetRenderDrawColor(ren, 255, 224, 72, 255);
        SDL_RenderDrawRect(ren, &panel);

        std::ostringstream s1, s2, s3, s4, s5;
        s1 << "STATION: " << pb.instance_id << " (" << fir::to_string(pb.brick_class) << ")";
        s2 << "OEM SKU: " << cb.spec.sku;
        s3 << std::fixed << std::setprecision(1)
           << "UTIL: " << (ss ? ss->utilization * 100.0 : 0.0) << "%   JOBS: " << (ss ? ss->jobs_processed : 0);
        s4 << std::fixed << std::setprecision(0)
           << "MTBF: " << cb.spec.mtbf_hours << "H   MTTR: " << cb.spec.mttr_hours << "H   PWR: " << cb.spec.power_kva << "KVA";
        s5 << std::fixed << std::setprecision(0)
           << "CAPEX: $" << (cb.spec.capex_usd / 1000.0) << "K   OPEX: $" << cb.spec.hourly_opex_usd << "/HR";

        draw_text(ren, px + 12, py + 12, "STATION INSPECTOR", 2, SDL_Color{255, 224, 72, 255});
        draw_text(ren, px + 12, py + 38, s1.str(), 1, SDL_Color{232, 240, 252, 255});
        draw_text(ren, px + 12, py + 58, s2.str(), 1, SDL_Color{165, 210, 255, 255});
        draw_text(ren, px + 12, py + 78, s3.str(), 1, SDL_Color{105, 238, 160, 255});
        draw_text(ren, px + 12, py + 98, s4.str(), 1, SDL_Color{205, 215, 230, 255});
        draw_text(ren, px + 12, py + 118, s5.str(), 1, SDL_Color{205, 215, 230, 255});
    }

    // Crisis / Re-Opt KPI Delta Banner (bottom-left overlay)
    if (!delta_banner.empty()) {
        int bw = 620, bh = 34;
        SDL_Rect ban{16, win_h - bh - 16, bw, bh};
        bool healthy = (sim.otd_rate >= 0.94);
        SDL_SetRenderDrawColor(ren, healthy ? 18 : 68, healthy ? 52 : 20, healthy ? 34 : 24, 245);
        SDL_RenderFillRect(ren, &ban);
        SDL_SetRenderDrawColor(ren, healthy ? 84 : 248, healthy ? 235 : 98, healthy ? 148 : 88, 255);
        SDL_RenderDrawRect(ren, &ban);
        std::ostringstream ds;
        ds << std::fixed << std::setprecision(1) << delta_banner
           << "  |  BASE OTD: " << (baseline_otd * 100.0) << "% -> NOW: " << (sim.otd_rate * 100.0) << "%";
        draw_text(ren, 28, win_h - bh - 6, ds.str(), 1, SDL_Color{245, 248, 255, 255});
    }

    // Top HUD bar
    SDL_Rect hud{0, 0, win_w, hud_h};
    SDL_SetRenderDrawColor(ren, 18, 23, 32, 255);
    SDL_RenderFillRect(ren, &hud);
    SDL_SetRenderDrawColor(ren, 62, 78, 102, 255);
    SDL_RenderDrawLine(ren, 0, hud_h - 1, win_w, hud_h - 1);

    std::ostringstream l1, l2;
    std::string short_id = fg.factory_id.size() > 22 ? fg.factory_id.substr(0, 22) : fg.factory_id;
    l1 << std::fixed << std::setprecision(1)
       << "FORGE-VIEW | " << short_id << " | STATIONS:" << fg.bricks.size()
       << " | " << crisis.name << " | SIM:" << std::setprecision(2) << sim.sim_wall_ms << "MS";
    l2 << std::fixed << std::setprecision(1)
       << "OTD: " << (sim.otd_rate * 100.0) << "%   OEE: " << (sim.factory_oee * 100.0)
       << "%   UNIT COST: $" << sim.unit_cost_usd
       << "   CAPEX: $" << (sim.total_capex_usd / 1e6) << "M   THRU: "
       << static_cast<int>(sim.throughput_parts_per_yr) << "/YR";

    draw_text(ren, 16, 12, l1.str(), 2, SDL_Color{228, 238, 252, 255});
    SDL_Color kpi_col = (sim.otd_rate >= 0.95) ? SDL_Color{84, 235, 148, 255} : SDL_Color{250, 108, 92, 255};
    draw_text(ren, 16, 36, l2.str(), 2, kpi_col);
    draw_text(
        ren,
        16,
        62,
        "[1] 10-OFFLINE  [2] 2X-SURGE  [3] DEFECT-STORM  [0] BASELINE  [R] LIVE RE-OPT  [CLICK] INSPECT  " + status_msg,
        1,
        SDL_Color{165, 182, 206, 255});
}

} // namespace

int main(int argc, char** argv) {
    std::string factory_json;
    std::string snapshot_bmp;
    std::string crisis_arg = "none";
    std::string status_override;
    int select_brick = -1;
    double anim_phase = 0.35;
    bool run_reopt_in_snapshot = false;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--factory" && i + 1 < argc) factory_json = argv[++i];
        else if (a == "--headless-snapshot" && i + 1 < argc) snapshot_bmp = argv[++i];
        else if (a == "--snapshot-reopt") run_reopt_in_snapshot = true;
        else if (a == "--crisis" && i + 1 < argc) crisis_arg = argv[++i];
        else if (a == "--select-brick" && i + 1 < argc) select_brick = std::stoi(argv[++i]);
        else if (a == "--anim-phase" && i + 1 < argc) anim_phase = std::stod(argv[++i]);
        else if (a == "--status" && i + 1 < argc) status_override = argv[++i];
    }

    forge_ecs::BrickCatalog cat;
    fir::FactoryGraph fg;
    std::vector<forge_ecs::PartDemand> dems;
    int shifts = 2;

    if (!factory_json.empty()) {
        std::ifstream ifs(factory_json);
        if (!ifs) {
            std::cerr << "Cannot open factory JSON: " << factory_json << "\n";
            return 1;
        }
        json j;
        ifs >> j;
        if (j.contains("factory")) {
            fg = fir::factory_graph_from_json(j["factory"]);
            shifts = j.value("shifts", 2);
            if (j.contains("demands") && j["demands"].is_array()) {
                for (const auto& dj : j["demands"]) {
                    forge_ecs::PartDemand d;
                    d.part_id = dj.value("part_id", "");
                    d.annual_qty = dj.value("annual_qty", 1000);
                    d.due_lead_hours = dj.value("due_lead_hours", 96.0);
                    d.raw_material_usd = dj.value("raw_material_usd", 40.0);
                    d.late_penalty_usd = dj.value("late_penalty_usd", 150.0);
                    d.scrap_cost_usd = dj.value("scrap_cost_usd", 160.0);
                    d.base_rework_prob = dj.value("base_rework_prob", 0.05);
                    d.unrecoverable_scrap_prob = dj.value("unrecoverable_scrap_prob", 0.008);
                    d.is_npi = dj.value("is_npi", false);
                    dems.push_back(d);
                }
            }
        } else {
            fg = fir::factory_graph_from_json(j);
        }
        fg = forge_ecs::pack_factory_floor(fg, cat);
    } else {
        build_default_demo(cat, fg, dems);
    }

    forge_ecs::SimConfig cfg;
    cfg.shifts_per_day = shifts;
    forge_ecs::CrisisSpec crisis;
    auto base_sim = forge_ecs::simulate_factory(fg, dems, cat, cfg, crisis);
    double baseline_otd = base_sim.otd_rate;

    std::string delta_banner;
    if (crisis_arg == "offline") {
        crisis = forge_ecs::CrisisSpec{forge_ecs::CrisisType::MachinesOffline, "10_MACHINES_OFFLINE", 120, 150, 10, 1.0, 1.0, 1.0};
        delta_banner = "CRISIS SHOCK: 10 MACHINES OFFLINE (30 DAYS)";
    } else if (crisis_arg == "surge") {
        crisis = forge_ecs::CrisisSpec{forge_ecs::CrisisType::DemandSurge, "2X_DEMAND_SURGE", 90, 180, 0, 2.0, 1.0, 1.0};
        delta_banner = "CRISIS SHOCK: 2X WARTIME DEMAND SURGE";
    } else if (crisis_arg == "storm") {
        crisis = forge_ecs::CrisisSpec{forge_ecs::CrisisType::VendorBatchStorm, "VENDOR_DEFECT_STORM", 200, 245, 0, 1.0, 4.5, 1.0};
        delta_banner = "CRISIS SHOCK: 4.5X VENDOR LOT DEFECT STORM";
    }

    auto sim = forge_ecs::simulate_factory(fg, dems, cat, cfg, crisis);
    auto tokens = build_flow_tokens(fg);

    const int win_w = 1280;
    const int win_h = 800;
    double cam_x = fg.shell_x_m * 0.5;
    double cam_y = fg.shell_y_m * 0.5;
    double zoom = std::min((win_w - 80.0) / std::max(10.0, fg.shell_x_m), (win_h - 130.0) / std::max(10.0, fg.shell_y_m));

    if (!snapshot_bmp.empty()) {
        std::string smsg = status_override.empty() ? "HEADLESS SNAPSHOT" : status_override;
        if (run_reopt_in_snapshot) {
            auto opt = forge_ecs::optimize_factory_sa(fg, dems, cat, cfg, {}, 12500000.0, 45, 42);
            fg = opt.best_factory;
            sim = forge_ecs::simulate_factory(fg, dems, cat, cfg, crisis);
            tokens = build_flow_tokens(fg);
            std::ostringstream db;
            db << std::fixed << std::setprecision(0) << "LIVE RE-OPT COMPLETED IN " << opt.opt_wall_ms << "MS";
            delta_banner = db.str();
            smsg = db.str();
        }
        SDL_Surface* surf = SDL_CreateRGBSurfaceWithFormat(0, win_w, win_h, 32, SDL_PIXELFORMAT_ARGB8888);
        if (!surf) {
            std::cerr << "SDL_CreateRGBSurfaceWithFormat failed: " << SDL_GetError() << "\n";
            return 1;
        }
        SDL_Renderer* ren = SDL_CreateSoftwareRenderer(surf);
        render_scene(ren, win_w, win_h, fg, cat, sim, crisis, tokens, anim_phase, cam_x, cam_y, zoom, smsg, select_brick, baseline_otd, delta_banner);
        SDL_RenderPresent(ren);
        int rc = SDL_SaveBMP(surf, snapshot_bmp.c_str());
        SDL_DestroyRenderer(ren);
        SDL_FreeSurface(surf);
        if (rc != 0) {
            std::cerr << "SDL_SaveBMP failed: " << SDL_GetError() << "\n";
            return 1;
        }
        std::cout << "Saved headless forge-view snapshot -> " << snapshot_bmp << "\n";
        return 0;
    }

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        std::cerr << "SDL_Init failed: " << SDL_GetError() << "\n";
        return 1;
    }
    SDL_Window* win = SDL_CreateWindow(
        "ForgeECS | forge-view 120 FPS Interactive Factory Sandbox",
        SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED,
        win_w,
        win_h,
        SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
    SDL_Renderer* ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);

    bool running = true;
    bool paused = false;
    bool dragging = false;
    int last_mx = 0, last_my = 0;
    double anim_t = 0.0;
    std::string status_msg = "READY";
    uint64_t prev_ticks = SDL_GetPerformanceCounter();
    double freq = static_cast<double>(SDL_GetPerformanceFrequency());

    while (running) {
        uint64_t now = SDL_GetPerformanceCounter();
        double dt = static_cast<double>(now - prev_ticks) / std::max(1.0, freq);
        prev_ticks = now;
        if (!paused) anim_t += dt;

        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) running = false;
            else if (ev.type == SDL_KEYDOWN) {
                switch (ev.key.keysym.sym) {
                    case SDLK_ESCAPE: running = false; break;
                    case SDLK_SPACE: paused = !paused; break;
                    case SDLK_0:
                        crisis = forge_ecs::CrisisSpec{};
                        sim = forge_ecs::simulate_factory(fg, dems, cat, cfg, crisis);
                        delta_banner.clear();
                        status_msg = "RESET BASELINE";
                        break;
                    case SDLK_1:
                        crisis = forge_ecs::CrisisSpec{forge_ecs::CrisisType::MachinesOffline, "10_MACHINES_OFFLINE", 120, 150, 10, 1.0, 1.0, 1.0};
                        sim = forge_ecs::simulate_factory(fg, dems, cat, cfg, crisis);
                        delta_banner = "CRISIS SHOCK: 10 MACHINES OFFLINE (30 DAYS)";
                        status_msg = "CRISIS INJECTED: 10 OFFLINE";
                        break;
                    case SDLK_2:
                        crisis = forge_ecs::CrisisSpec{forge_ecs::CrisisType::DemandSurge, "2X_DEMAND_SURGE", 90, 180, 0, 2.0, 1.0, 1.0};
                        sim = forge_ecs::simulate_factory(fg, dems, cat, cfg, crisis);
                        delta_banner = "CRISIS SHOCK: 2X WARTIME DEMAND SURGE";
                        status_msg = "CRISIS INJECTED: 2X SURGE";
                        break;
                    case SDLK_3:
                        crisis = forge_ecs::CrisisSpec{forge_ecs::CrisisType::VendorBatchStorm, "VENDOR_DEFECT_STORM", 200, 245, 0, 1.0, 4.5, 1.0};
                        sim = forge_ecs::simulate_factory(fg, dems, cat, cfg, crisis);
                        delta_banner = "CRISIS SHOCK: 4.5X VENDOR LOT DEFECT STORM";
                        status_msg = "CRISIS INJECTED: VENDOR STORM";
                        break;
                    case SDLK_r: {
                        auto opt = forge_ecs::optimize_factory_sa(fg, dems, cat, cfg, {}, 12500000.0, 45, 99);
                        fg = opt.best_factory;
                        sim = forge_ecs::simulate_factory(fg, dems, cat, cfg, crisis);
                        tokens = build_flow_tokens(fg);
                        std::ostringstream os;
                        os << std::fixed << std::setprecision(0) << "LIVE RE-OPT COMPLETED IN " << opt.opt_wall_ms << "MS";
                        delta_banner = os.str();
                        status_msg = os.str();
                        break;
                    }
                    case SDLK_u: {
                        std::string out_u = "forge_view_export.usda";
                        if (forge_ecs::export_factory_to_usda(fg, cat, out_u, &sim)) {
                            status_msg = "EXPORTED " + out_u;
                        }
                        break;
                    }
                    default: break;
                }
            } else if (ev.type == SDL_MOUSEWHEEL) {
                zoom = std::clamp(zoom * (ev.wheel.y > 0 ? 1.12 : 0.89), 2.0, 30.0);
            } else if (ev.type == SDL_MOUSEBUTTONDOWN && ev.button.button == SDL_BUTTON_LEFT) {
                dragging = true;
                last_mx = ev.button.x;
                last_my = ev.button.y;
                // Hit-test clickable OEM LEGO brick
                int cw = win_w, ch = win_h;
                SDL_GetWindowSize(win, &cw, &ch);
                double wx = (ev.button.x - cw * 0.5) / zoom + cam_x;
                double wy = (ev.button.y - (84.0 + (ch - 84.0) * 0.5)) / zoom + cam_y;
                select_brick = -1;
                for (size_t bi = 0; bi < fg.bricks.size(); ++bi) {
                    const auto& pb = fg.bricks[bi];
                    auto opt = cat.find_by_sku(pb.sku);
                    forge_ecs::CatalogBrick cb = opt.has_value() ? *opt : cat.default_for_class(pb.brick_class);
                    if (std::abs(wx - pb.x_m) <= cb.spec.footprint_x_m * 0.6 &&
                        std::abs(wy - pb.y_m) <= cb.spec.footprint_y_m * 0.6) {
                        select_brick = static_cast<int>(bi);
                        break;
                    }
                }
            } else if (ev.type == SDL_MOUSEBUTTONUP && ev.button.button == SDL_BUTTON_LEFT) {
                dragging = false;
            } else if (ev.type == SDL_MOUSEMOTION && dragging) {
                cam_x -= (ev.motion.x - last_mx) / zoom;
                cam_y -= (ev.motion.y - last_my) / zoom;
                last_mx = ev.motion.x;
                last_my = ev.motion.y;
            }
        }

        int cw = win_w, ch = win_h;
        SDL_GetWindowSize(win, &cw, &ch);
        render_scene(ren, cw, ch, fg, cat, sim, crisis, tokens, anim_t, cam_x, cam_y, zoom, status_msg, select_brick, baseline_otd, delta_banner);
        SDL_RenderPresent(ren);
    }

    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
