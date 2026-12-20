// TickScope viewer: live L3 order book, trades, depth and engine latency.
//
// Reads what the live engine (src/live.cpp) publishes in shared memory and sends it pace,
// pause, day, book and restart commands. Runs as its own process: the engine never waits for
// it, so opening or closing the viewer does not change the engine's latency.
//
//   viewer [--screenshot out.png --frames N]     (screenshot mode is for documentation/tests)
//
// Dear ImGui + ImPlot on GLFW / OpenGL 3.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include "implot.h"
#ifndef GLFW_INCLUDE_NONE
#define GLFW_INCLUDE_NONE
#endif
#include <GLFW/glfw3.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include "tickscope/live_shm.hpp"

namespace L = tickscope::live;

// ---- palette (dark) --------------------------------------------------------------------
static const ImVec4 BG        {0.055f, 0.067f, 0.090f, 1.00f};
static const ImVec4 PANEL     {0.078f, 0.094f, 0.125f, 1.00f};
static const ImVec4 PANEL_HI  {0.110f, 0.133f, 0.176f, 1.00f};
static const ImVec4 BORDER    {0.180f, 0.208f, 0.259f, 1.00f};
static const ImVec4 TEXT      {0.86f, 0.89f, 0.93f, 1.00f};
static const ImVec4 TEXT_DIM  {0.52f, 0.57f, 0.64f, 1.00f};
static const ImVec4 ACCENT    {0.33f, 0.56f, 1.00f, 1.00f};
static const ImVec4 BID       {0.20f, 0.74f, 0.47f, 1.00f};
static const ImVec4 ASK       {0.93f, 0.33f, 0.33f, 1.00f};
static const ImVec4 WARN      {0.98f, 0.76f, 0.30f, 1.00f};

static ImU32 col(const ImVec4& c, float a = 1.0f) { return ImGui::ColorConvertFloat4ToU32(ImVec4(c.x, c.y, c.z, c.w * a)); }
static ImVec4 mix(const ImVec4& a, const ImVec4& b, float t) {
    return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t);
}

static void apply_theme(float scale) {
    ImGuiStyle& s = ImGui::GetStyle();
    ImGui::StyleColorsDark(&s);
    s.WindowRounding = 0; s.ChildRounding = 6; s.FrameRounding = 4; s.GrabRounding = 4; s.PopupRounding = 4;
    s.WindowPadding = ImVec2(10, 8); s.FramePadding = ImVec2(8, 4); s.ItemSpacing = ImVec2(8, 6);
    s.WindowBorderSize = 0; s.ChildBorderSize = 1; s.FrameBorderSize = 0;
    ImVec4* c = s.Colors;
    c[ImGuiCol_Text] = TEXT;                c[ImGuiCol_TextDisabled] = TEXT_DIM;
    c[ImGuiCol_WindowBg] = BG;              c[ImGuiCol_ChildBg] = PANEL;          c[ImGuiCol_PopupBg] = PANEL_HI;
    c[ImGuiCol_Border] = BORDER;            c[ImGuiCol_FrameBg] = PANEL_HI;       c[ImGuiCol_FrameBgHovered] = mix(PANEL_HI, ACCENT, 0.25f);
    c[ImGuiCol_FrameBgActive] = mix(PANEL_HI, ACCENT, 0.4f);
    c[ImGuiCol_Button] = PANEL_HI;          c[ImGuiCol_ButtonHovered] = mix(PANEL_HI, ACCENT, 0.35f);
    c[ImGuiCol_ButtonActive] = mix(PANEL_HI, ACCENT, 0.6f);
    c[ImGuiCol_Header] = mix(PANEL_HI, ACCENT, 0.3f); c[ImGuiCol_HeaderHovered] = mix(PANEL_HI, ACCENT, 0.45f);
    c[ImGuiCol_HeaderActive] = mix(PANEL_HI, ACCENT, 0.6f);
    c[ImGuiCol_PlotHistogram] = ACCENT;     c[ImGuiCol_Separator] = BORDER;
    c[ImGuiCol_TableHeaderBg] = PANEL_HI;   c[ImGuiCol_TableBorderLight] = BORDER; c[ImGuiCol_TableBorderStrong] = BORDER;
    c[ImGuiCol_TableRowBgAlt] = ImVec4(1, 1, 1, 0.025f);
    s.ScaleAllSizes(scale);

    ImPlotStyle& p = ImPlot::GetStyle();
    ImPlot::StyleColorsDark(&p);
    p.Colors[ImPlotCol_FrameBg] = PANEL;    p.Colors[ImPlotCol_PlotBg] = BG;
    p.Colors[ImPlotCol_PlotBorder] = BORDER; p.Colors[ImPlotCol_LegendBg] = ImVec4(PANEL_HI.x, PANEL_HI.y, PANEL_HI.z, 0.9f);
    p.Colors[ImPlotCol_AxisGrid] = ImVec4(1, 1, 1, 0.06f);
    p.Colors[ImPlotCol_AxisText] = TEXT_DIM;
    p.UseLocalTime = false;                 // times are shifted to Chicago before plotting
    p.Use24HourClock = true;
    p.PlotPadding = ImVec2(8, 8);
}

// ---- time ------------------------------------------------------------------------------
static int64_t days_from_civil(int64_t y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = unsigned(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + int64_t(doe) - 719468;
}

static int64_t year_of(int64_t days) {             // civil year of a day count since 1970-01-01
    const int64_t z = days + 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = unsigned(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned m = mp < 10 ? mp + 3 : mp - 9;
    return int64_t(yoe) + era * 400 + (m <= 2);
}

// Seconds to add to UTC for US Central time (CDT from the 2nd Sunday of March to the 1st Sunday of November).
static int ct_offset(int64_t unix_s) {
    const int64_t y = year_of(unix_s / 86400);
    auto nth_sunday = [](int64_t yr, unsigned month, int n) {
        const int64_t first = days_from_civil(yr, month, 1);
        const int wd = int(((first + 4) % 7 + 7) % 7);   // 0 = Sunday (1970-01-01 was a Thursday)
        return first + (7 - wd) % 7 + 7 * (n - 1);
    };
    const int64_t start = nth_sunday(y, 3, 2) * 86400 + 8 * 3600;    // 02:00 CST = 08:00 UTC
    const int64_t end = nth_sunday(y, 11, 1) * 86400 + 7 * 3600;     // 02:00 CDT = 07:00 UTC
    return (unix_s >= start && unix_s < end) ? -5 * 3600 : -6 * 3600;
}

static double ct_seconds(uint64_t ns) {                // for ImPlot time axes (shown as UTC = CT)
    const double s = double(ns) * 1e-9;
    return s + ct_offset(int64_t(s));
}

static std::string ct_clock(uint64_t ns) {
    if (!ns) return "--:--:--.---";
    const double s = ct_seconds(ns);
    const int64_t whole = int64_t(std::floor(s));
    const int ms = int((s - double(whole)) * 1000.0);
    const int64_t sod = ((whole % 86400) + 86400) % 86400;
    char b[32];
    std::snprintf(b, sizeof b, "%02d:%02d:%02d.%03d", int(sod / 3600), int(sod / 60 % 60), int(sod % 60), ms);
    return b;
}

static int clock_axis(double v, char* buf, int size, void*) {   // CT seconds -> HH:MM:SS
    const int64_t sod = ((int64_t(std::floor(v)) % 86400) + 86400) % 86400;
    return std::snprintf(buf, size_t(size), "%02d:%02d:%02d", int(sod / 3600), int(sod / 60 % 60), int(sod % 60));
}

static std::string fmt_ns(double ns) {
    char b[32];
    if (ns >= 1e6) std::snprintf(b, sizeof b, "%.2f ms", ns / 1e6);
    else if (ns >= 1e4) std::snprintf(b, sizeof b, "%.1f us", ns / 1e3);
    else std::snprintf(b, sizeof b, "%.0f ns", ns);
    return b;
}

static std::string fmt_count(double x) {
    char b[32];
    if (x >= 1e6) std::snprintf(b, sizeof b, "%.2f M", x / 1e6);
    else if (x >= 1e3) std::snprintf(b, sizeof b, "%.1f k", x / 1e3);
    else std::snprintf(b, sizeof b, "%.0f", x);
    return b;
}

static double px(int64_t mantissa) { return double(mantissa) * 1e-11; }   // ES: DisplayFactor 0.01

// ---- connection to the engine ----------------------------------------------------------
struct Feed {
    L::Shared* sh = nullptr;
    L::Status st{};
    L::BookSnap* book = new L::BookSnap{};
    L::Stats stats{};
    uint64_t last_heartbeat = 0;
    double last_beat_time = 0;
    double last_try = -10;
    bool alive = false;

    void poll(double now) {
        if (!sh) {
            if (now - last_try < 0.5) return;
            last_try = now;
            sh = L::open_shared(false);
            last_beat_time = now;
            if (!sh) return;
        }
        L::Status s;
        if (sh->status.read(s)) st = s;
        sh->book.read(*book);
        L::Stats x;
        if (sh->stats.read(x)) stats = x;
        if (st.heartbeat != last_heartbeat) { last_heartbeat = st.heartbeat; last_beat_time = now; }
        alive = now - last_beat_time < 3.0;
        if (!alive && now - last_beat_time > 5.0) {       // engine gone or restarted: remap
            L::close_shared(sh, false);
            sh = nullptr;
            last_try = now;
        }
    }
};

// ---- history kept by the viewer ---------------------------------------------------------
struct History {
    std::vector<double> qt, bid, ask;                 // top of book over replay time (CT seconds)
    std::vector<double> buy_t, buy_px, buy_sz, sell_t, sell_px, sell_sz;
    std::vector<double> lat_t, lat_p50, lat_p99, lat_p999;   // engine total latency over wall time
    uint64_t last_capture = 0, last_trades = 0, last_stats = 0;
    uint64_t trades_total = 0;
    std::unordered_map<uint64_t, double> first_seen;  // order id -> wall time first shown
    bool suppress_flash = true;

    void clear() {
        qt.clear(); bid.clear(); ask.clear();
        buy_t.clear(); buy_px.clear(); buy_sz.clear(); sell_t.clear(); sell_px.clear(); sell_sz.clear();
        last_capture = 0; last_trades = 0; trades_total = 0;
        first_seen.clear();
        suppress_flash = true;
    }

    template <class V>
    static void trim(V& v, size_t keep) { if (v.size() > keep) v.erase(v.begin(), v.begin() + long(v.size() - keep)); }

    void update(Feed& f, double now) {
        const L::BookSnap& b = *f.book;
        if (b.capture_ns && b.capture_ns != last_capture && b.n_bid && b.n_ask) {
            if (b.capture_ns < last_capture) clear();
            last_capture = b.capture_ns;
            qt.push_back(ct_seconds(b.capture_ns));
            bid.push_back(px(b.bid[0].price));
            ask.push_back(px(b.ask[0].price));
            if (qt.size() > 60000) { trim(qt, 40000); trim(bid, 40000); trim(ask, 40000); }
        }
        if (f.sh) {
            const uint64_t n = f.sh->trade_count.load(std::memory_order_acquire);
            if (n < last_trades) { last_trades = 0; }
            uint64_t from = std::max(last_trades, n > uint64_t(L::TRADES) ? n - L::TRADES : 0);
            for (uint64_t k = from; k < n; ++k) {
                const L::Trade t = f.sh->trades[k % L::TRADES];
                const double sz = std::sqrt(double(std::max(1, t.qty)));
                if (t.aggressor == 1) { buy_t.push_back(ct_seconds(t.capture_ns)); buy_px.push_back(px(t.price)); buy_sz.push_back(sz); }
                else { sell_t.push_back(ct_seconds(t.capture_ns)); sell_px.push_back(px(t.price)); sell_sz.push_back(sz); }
                ++trades_total;
            }
            last_trades = n;
            if (buy_t.size() > 20000) { trim(buy_t, 15000); trim(buy_px, 15000); trim(buy_sz, 15000); }
            if (sell_t.size() > 20000) { trim(sell_t, 15000); trim(sell_px, 15000); trim(sell_sz, 15000); }
        }
        if (f.stats.updated_wall_ns != last_stats && f.stats.window_packets) {
            last_stats = f.stats.updated_wall_ns;
            lat_t.push_back(now);
            lat_p50.push_back(f.stats.stage[7].p50);
            lat_p99.push_back(f.stats.stage[7].p99);
            lat_p999.push_back(f.stats.stage[7].p999);
            if (lat_t.size() > 2000) { trim(lat_t, 1500); trim(lat_p50, 1500); trim(lat_p99, 1500); trim(lat_p999, 1500); }
        }
        // order first-seen times (for the "new order" flash)
        size_t live = 0;
        for (int side = 0; side < 2; ++side) {
            const L::ShownLevel* lv = side ? b.ask : b.bid;
            const int n = side ? b.n_ask : b.n_bid;
            for (int i = 0; i < n; ++i)
                for (int k = 0; k < lv[i].n_shown; ++k) {
                    auto [it, inserted] = first_seen.try_emplace(lv[i].orders[k].order_id, suppress_flash ? -1e9 : now);
                    (void)it; (void)inserted;
                    ++live;
                }
        }
        if (live) suppress_flash = false;
        if (first_seen.size() > 4 * live + 4096) {            // forget orders no longer shown
            std::unordered_map<uint64_t, double> keep;
            for (int side = 0; side < 2; ++side) {
                const L::ShownLevel* lv = side ? b.ask : b.bid;
                const int n = side ? b.n_ask : b.n_bid;
                for (int i = 0; i < n; ++i)
                    for (int k = 0; k < lv[i].n_shown; ++k) {
                        auto it = first_seen.find(lv[i].orders[k].order_id);
                        if (it != first_seen.end()) keep.insert(*it);
                    }
            }
            first_seen.swap(keep);
        }
    }
};

// ---- panels ----------------------------------------------------------------------------
static const char* BOOK_NAMES[] = {"baseline", "flat", "pool", "hash"};
static const char* STATE_NAMES[] = {"Loading", "Catching up", "Running", "Paused", "Finished"};

static void section_title(const char* title, const char* hint = nullptr) {
    ImGui::PushStyleColor(ImGuiCol_Text, TEXT);
    ImGui::TextUnformatted(title);
    ImGui::PopStyleColor();
    if (hint) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", hint);
    }
}

static void top_bar(Feed& f, float scale) {
    const L::Status& st = f.st;
    ImGui::PushStyleColor(ImGuiCol_Text, ACCENT);
    ImGui::TextUnformatted("TickScope");
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::TextDisabled("live L3 order book  |  CME ES  |  SecurityID %d", st.security ? st.security : 4916);

    ImGui::SameLine(ImGui::GetWindowWidth() - 330 * scale);
    if (!f.sh) ImGui::TextColored(WARN, "waiting for engine (run_live.sh starts it)");
    else if (!f.alive) ImGui::TextColored(WARN, "engine not responding");
    else {
        const int s = std::clamp(int(st.state), 0, 4);
        ImGui::TextColored(st.state == L::RunState::Running ? BID : WARN, "%s", STATE_NAMES[s]);
        ImGui::SameLine();
        ImGui::TextDisabled("replay clock");
        ImGui::SameLine();
        ImGui::Text("%s CT", ct_clock(st.capture_ns).c_str());
    }

    if (!f.sh) return;
    L::Control& c = f.sh->control;

    // day
    ImGui::SetNextItemWidth(120 * scale);
    const char* day_label = st.n_days ? st.days[std::min(st.day, st.n_days - 1)] : "-";
    if (ImGui::BeginCombo("##day", day_label)) {
        for (uint32_t d = 0; d < st.n_days; ++d)
            if (ImGui::Selectable(st.days[d], d == st.day)) c.send(L::Cmd::Day, int32_t(d));
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Captured day to replay");

    // speed
    ImGui::SameLine();
    ImGui::TextDisabled("speed");
    static const double speeds[] = {1, 10, 100, 1000, 0};
    static const char* labels[] = {"x1", "x10", "x100", "x1000", "max"};
    const double cur = c.speed();
    for (int k = 0; k < 5; ++k) {
        ImGui::SameLine();
        const bool on = cur == speeds[k];
        if (on) ImGui::PushStyleColor(ImGuiCol_Button, mix(PANEL_HI, ACCENT, 0.55f));
        if (ImGui::Button(labels[k], ImVec2(52 * scale, 0))) c.set_speed(speeds[k]);
        if (on) ImGui::PopStyleColor();
    }
    ImGui::SetItemTooltip("max = back to back, as fast as the engine can go");

    ImGui::SameLine();
    const bool paused = c.paused.load() != 0;
    if (ImGui::Button(paused ? "Resume" : "Pause", ImVec2(70 * scale, 0))) c.paused.store(paused ? 0 : 1);
    ImGui::SameLine();
    if (ImGui::Button("Restart", ImVec2(70 * scale, 0))) c.send(L::Cmd::Restart);

    // book implementation
    ImGui::SameLine();
    ImGui::TextDisabled("book");
    int cur_book = 3;
    for (int k = 0; k < 4; ++k) if (std::strcmp(st.book, BOOK_NAMES[k]) == 0) cur_book = k;
    for (int k = 0; k < 4; ++k) {
        ImGui::SameLine();
        const bool on = k == cur_book;
        if (on) ImGui::PushStyleColor(ImGuiCol_Button, mix(PANEL_HI, ACCENT, 0.55f));
        if (ImGui::Button(BOOK_NAMES[k], ImVec2(72 * scale, 0)) && !on) c.send(L::Cmd::Book, k);
        if (on) ImGui::PopStyleColor();
    }
    ImGui::SetItemTooltip("Switch the order-book implementation live; the engine rebuilds the book up to the current packet");

    // progress
    ImGui::SameLine();
    const double frac = st.packets_total ? double(st.packets_done) / double(st.packets_total) : 0.0;
    char overlay[96];
    std::snprintf(overlay, sizeof overlay, "%s / %s packets", fmt_count(double(st.packets_done)).c_str(),
                  fmt_count(double(st.packets_total)).c_str());
    ImGui::ProgressBar(float(frac), ImVec2(-1, 0), overlay);
}

// Price ladder: one row per price; queue of each level drawn order by order, front of the
// queue next to the price. Block width grows with order size.
static void ladder(const L::BookSnap& b, History& h, double now, float scale) {
    section_title("Order book (L3)", "  each block = one resting order, front of the queue next to the price");
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float W = ImGui::GetContentRegionAvail().x;
    const float H = ImGui::GetContentRegionAvail().y;
    const int rows = b.n_ask + b.n_bid;
    if (!rows) { ImGui::TextDisabled("(book is empty: it fills as orders arrive; the capture has no snapshot)"); return; }

    const float price_w = 86 * scale, qty_w = 74 * scale;
    const float side_w = (W - price_w - 2 * qty_w) * 0.5f;
    const float row_h = std::clamp((H - 40 * scale) / float(rows), 12 * scale, 30 * scale);
    const float x_bid_end = origin.x + side_w;               // bid blocks grow leftwards from here
    const float x_price = origin.x + side_w + qty_w;
    const float x_ask_start = x_price + price_w + qty_w;      // ask blocks grow rightwards from here
    const float gap = 2 * scale;

    // header
    dl->AddText(ImVec2(origin.x + 4, origin.y), col(TEXT_DIM), "bid queue");
    dl->AddText(ImVec2(x_bid_end + 6, origin.y), col(TEXT_DIM), "bid qty");
    dl->AddText(ImVec2(x_price + 20 * scale, origin.y), col(TEXT_DIM), "price");
    dl->AddText(ImVec2(x_price + price_w + 6, origin.y), col(TEXT_DIM), "ask qty");
    dl->AddText(ImVec2(x_ask_start + 6, origin.y), col(TEXT_DIM), "ask queue");
    float y = origin.y + 22 * scale;

    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const L::ShownOrder* hovered = nullptr;
    int hovered_pos = 0, hovered_count = 0;
    double hovered_px = 0;

    auto draw_row = [&](const L::ShownLevel& lv, bool is_bid, bool best) {
        const ImVec2 r0(origin.x, y), r1(origin.x + W, y + row_h - 1);
        dl->AddRectFilled(r0, r1, col(best ? PANEL_HI : PANEL), 0);
        const ImVec4 base = is_bid ? BID : ASK;
        char buf[48];
        // price
        std::snprintf(buf, sizeof buf, "%.2f", px(lv.price));
        const ImVec2 ts = ImGui::CalcTextSize(buf);
        dl->AddText(ImVec2(x_price + (price_w - ts.x) * 0.5f, y + (row_h - ts.y) * 0.5f), col(best ? TEXT : mix(TEXT, base, 0.35f)), buf);
        // qty and order count
        std::snprintf(buf, sizeof buf, "%lld (%d)", (long long)lv.qty, lv.count);
        const ImVec2 qs = ImGui::CalcTextSize(buf);
        const float qx = is_bid ? x_price - qs.x - 6 * scale : x_price + price_w + 6 * scale;
        dl->AddText(ImVec2(qx, y + (row_h - qs.y) * 0.5f), col(base), buf);
        // queue
        float x = is_bid ? x_bid_end : x_ask_start;
        const float limit = is_bid ? origin.x : origin.x + W;
        const float bh = row_h - 6 * scale;
        for (int k = 0; k < lv.n_shown; ++k) {
            const L::ShownOrder& o = lv.orders[k];
            const float w = std::clamp(4.0f + 3.0f * float(o.qty), 5.0f, 48.0f) * scale;
            const float x0 = is_bid ? x - w : x, x1 = is_bid ? x : x + w;
            if (is_bid ? x0 < limit + 28 * scale : x1 > limit - 28 * scale) {
                std::snprintf(buf, sizeof buf, "+%d", lv.count - k);
                dl->AddText(ImVec2(is_bid ? limit + 2 : limit - 26 * scale, y + (row_h - qs.y) * 0.5f), col(TEXT_DIM), buf);
                break;
            }
            const auto it = h.first_seen.find(o.order_id);
            const double age = it == h.first_seen.end() ? 1e9 : now - it->second;
            const float flash = age < 0.5 ? float(1.0 - age / 0.5) : 0.0f;
            const ImVec4 c = mix(mix(base, BG, 0.25f), ImVec4(1, 1, 1, 1), flash * 0.7f);
            const ImVec2 b0(x0, y + 3 * scale), b1(x1, y + 3 * scale + bh);
            dl->AddRectFilled(b0, b1, col(c), 2 * scale);
            if (k == 0) dl->AddRect(b0, b1, col(TEXT, 0.85f), 2 * scale, 0, 1.5f * scale);   // next to fill
            if (mouse.x >= b0.x && mouse.x < b1.x && mouse.y >= b0.y && mouse.y < b1.y) {
                hovered = &o; hovered_pos = k; hovered_count = lv.count; hovered_px = px(lv.price);
            }
            x = is_bid ? x0 - gap : x1 + gap;
        }
        y += row_h;
    };

    for (int i = b.n_ask - 1; i >= 0; --i) draw_row(b.ask[i], false, i == 0);
    // spread line
    if (b.n_bid && b.n_ask) {
        y += 6 * scale;
        char buf[48];
        std::snprintf(buf, sizeof buf, "spread %.2f", px(b.ask[0].price - b.bid[0].price));
        dl->AddLine(ImVec2(origin.x, y + 1), ImVec2(origin.x + W, y + 1), col(ACCENT, 0.6f), 1.0f);
        const ImVec2 ts = ImGui::CalcTextSize(buf);
        dl->AddRectFilled(ImVec2(x_price + (price_w - ts.x) * 0.5f - 4, y - ts.y * 0.5f), ImVec2(x_price + (price_w + ts.x) * 0.5f + 4, y + ts.y * 0.5f + 2), col(BG));
        dl->AddText(ImVec2(x_price + (price_w - ts.x) * 0.5f, y - ts.y * 0.5f + 1), col(ACCENT), buf);
        y += 8 * scale;
    }
    for (int i = 0; i < b.n_bid; ++i) draw_row(b.bid[i], true, i == 0);
    ImGui::Dummy(ImVec2(W, y - origin.y));

    if (hovered) {
        ImGui::BeginTooltip();
        ImGui::Text("order %llu", (unsigned long long)hovered->order_id);
        ImGui::Text("%d lots at %.2f", hovered->qty, hovered_px);
        ImGui::Text("queue position %d of %d", hovered_pos + 1, hovered_count);
        ImGui::EndTooltip();
    }
}

static void price_chart(History& h, const L::Status& st, float height) {
    section_title("Top of book and trades", "  green = buyer-initiated, red = seller-initiated, size ~ lots");
    if (ImPlot::BeginPlot("##price", ImVec2(-1, height), ImPlotFlags_NoMenus | ImPlotFlags_NoBoxSelect)) {
        const double now = st.capture_ns ? ct_seconds(st.capture_ns) : (h.qt.empty() ? 0 : h.qt.back());
        const double span = st.speed == 0 || st.speed >= 100 ? 180 : 60;
        ImPlot::SetupAxes(nullptr, nullptr, ImPlotAxisFlags_None, ImPlotAxisFlags_AutoFit | ImPlotAxisFlags_RangeFit | ImPlotAxisFlags_Opposite);
        ImPlot::SetupAxisFormat(ImAxis_X1, clock_axis, nullptr);
        ImPlot::SetupAxisLimits(ImAxis_X1, now - span, now + span * 0.03, ImPlotCond_Always);
        ImPlot::SetupAxisFormat(ImAxis_Y1, "%.2f");
        ImPlot::SetupLegend(ImPlotLocation_NorthWest, ImPlotLegendFlags_Horizontal);
        const int n = int(h.qt.size());
        if (n) {
            ImPlotSpec sb; sb.LineColor = BID; sb.LineWeight = 1.6f;
            ImPlot::PlotStairs("best bid", h.qt.data(), h.bid.data(), n, sb);
            ImPlotSpec sa; sa.LineColor = ASK; sa.LineWeight = 1.6f;
            ImPlot::PlotStairs("best ask", h.qt.data(), h.ask.data(), n, sa);
        }
        auto trades = [](const char* name, const std::vector<double>& t, const std::vector<double>& p, std::vector<double>& sz,
                         const ImVec4& c, ImPlotMarker m) {
            if (t.empty()) return;
            static std::vector<float> sizes;
            sizes.resize(sz.size());
            for (size_t i = 0; i < sz.size(); ++i) sizes[i] = float(1.8 + 1.0 * sz[i]);
            ImPlotSpec s; s.Marker = m; s.MarkerFillColor = ImVec4(c.x, c.y, c.z, 0.35f); s.MarkerLineColor = ImVec4(c.x, c.y, c.z, 0.8f);
            s.MarkerSizes = sizes.data(); s.LineWeight = 1.0f;
            ImPlot::PlotScatter(name, t.data(), p.data(), int(t.size()), s);
        };
        trades("buy trades", h.buy_t, h.buy_px, h.buy_sz, BID, ImPlotMarker_Up);
        trades("sell trades", h.sell_t, h.sell_px, h.sell_sz, ASK, ImPlotMarker_Down);
        ImPlot::EndPlot();
    }
}

static void depth_chart(const L::BookSnap& b, float height) {
    section_title("Depth", "  cumulative size from the best price outward (snapshot levels)");
    if (ImPlot::BeginPlot("##depth", ImVec2(-1, height), ImPlotFlags_NoMenus | ImPlotFlags_NoBoxSelect | ImPlotFlags_NoLegend)) {
        ImPlot::SetupAxes(nullptr, nullptr, ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit | ImPlotAxisFlags_Opposite);
        ImPlot::SetupAxisFormat(ImAxis_X1, "%.2f");
        double bx[L::LEVELS], by[L::LEVELS], ax[L::LEVELS], ay[L::LEVELS];
        double cum = 0;
        for (int i = 0; i < b.n_bid; ++i) { cum += double(b.bid[i].qty); bx[b.n_bid - 1 - i] = px(b.bid[i].price); by[b.n_bid - 1 - i] = cum; }
        cum = 0;
        for (int i = 0; i < b.n_ask; ++i) { cum += double(b.ask[i].qty); ax[i] = px(b.ask[i].price); ay[i] = cum; }
        if (b.n_bid) {
            ImPlotSpec f; f.FillColor = BID; f.FillAlpha = 0.25f;
            ImPlot::PlotShaded("bids", bx, by, b.n_bid, 0.0, f);
            ImPlotSpec l; l.LineColor = BID; l.LineWeight = 1.8f;
            ImPlot::PlotLine("bids", bx, by, b.n_bid, l);
        }
        if (b.n_ask) {
            ImPlotSpec f; f.FillColor = ASK; f.FillAlpha = 0.25f;
            ImPlot::PlotShaded("asks", ax, ay, b.n_ask, 0.0, f);
            ImPlotSpec l; l.LineColor = ASK; l.LineWeight = 1.8f;
            ImPlot::PlotLine("asks", ax, ay, b.n_ask, l);
        }
        ImPlot::EndPlot();
    }
}

static void latency_panel(const Feed& f, History& h, float scale) {
    const L::Stats& s = f.stats;
    section_title("Engine latency per packet", "  last 65,536 packets; time from 'packet due' to 'order + snapshot out'");
    static const char* names[] = {"1 queue", "2 parse", "3 decode", "4 apply book", "5 top of book", "6 strategy", "7 out", "total"};
    const float table_w = 430 * scale;
    ImGui::BeginGroup();
    if (ImGui::BeginTable("lat", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerH, ImVec2(table_w, 0))) {
        ImGui::TableSetupColumn("stage", ImGuiTableColumnFlags_WidthFixed, 120 * scale);
        for (const char* c : {"mean", "p50", "p99", "p99.9"}) ImGui::TableSetupColumn(c, ImGuiTableColumnFlags_WidthFixed, 72 * scale);
        ImGui::TableHeadersRow();
        for (int k = 0; k < L::STAGES; ++k) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (k == 7) ImGui::TextColored(ACCENT, "%s", names[k]); else ImGui::TextUnformatted(names[k]);
            const double v[4] = {s.stage[k].mean, s.stage[k].p50, s.stage[k].p99, s.stage[k].p999};
            for (double x : v) { ImGui::TableNextColumn(); ImGui::TextUnformatted(fmt_ns(x).c_str()); }
        }
        ImGui::EndTable();
    }
    ImGui::TextDisabled("throughput %s pkt/s   snapshot publish %s   clock tick %.1f ns", fmt_count(s.packets_per_second).c_str(),
                        fmt_ns(s.publish_mean_ns).c_str(), s.clock_resolution_ns);
    ImGui::EndGroup();
    ImGui::SameLine();
    if (ImPlot::BeginPlot("##lat", ImVec2(-1, -1), ImPlotFlags_NoMenus | ImPlotFlags_NoBoxSelect)) {
        ImPlot::SetupAxes(nullptr, "ns", ImPlotAxisFlags_NoTickLabels, ImPlotAxisFlags_AutoFit | ImPlotAxisFlags_Opposite);
        ImPlot::SetupAxisScale(ImAxis_Y1, ImPlotScale_Log10);
        const double now = h.lat_t.empty() ? 0 : h.lat_t.back();
        ImPlot::SetupAxisLimits(ImAxis_X1, now - 60, now + 1, ImPlotCond_Always);
        ImPlot::SetupLegend(ImPlotLocation_NorthWest, ImPlotLegendFlags_Horizontal);
        const int n = int(h.lat_t.size());
        if (n) {
            ImPlotSpec a; a.LineColor = TEXT_DIM; a.LineWeight = 1.5f;
            ImPlot::PlotLine("p50", h.lat_t.data(), h.lat_p50.data(), n, a);
            ImPlotSpec b; b.LineColor = ACCENT; b.LineWeight = 1.8f;
            ImPlot::PlotLine("p99", h.lat_t.data(), h.lat_p99.data(), n, b);
            ImPlotSpec c; c.LineColor = WARN; c.LineWeight = 1.5f;
            ImPlot::PlotLine("p99.9", h.lat_t.data(), h.lat_p999.data(), n, c);
        }
        ImPlot::EndPlot();
    }
}

static void footer(const Feed& f, const History& h) {
    const L::Status& st = f.st;
    ImGui::TextDisabled("resting orders %s   |   trades %s   |   strategy orders %s   |   sequence gaps %llu   |   %.0f fps",
                        fmt_count(double(st.resting_orders)).c_str(), fmt_count(double(h.trades_total)).c_str(),
                        fmt_count(double(st.orders_out)).c_str(), (unsigned long long)st.sequence_gaps, ImGui::GetIO().Framerate);
}

// ---- main ------------------------------------------------------------------------------
static void save_png(const char* path, int w, int h) {
    using ReadPixels = void (*)(int, int, int, int, unsigned, unsigned, void*);
    auto read = reinterpret_cast<ReadPixels>(glfwGetProcAddress("glReadPixels"));
    if (!read) return;
    std::vector<unsigned char> px(size_t(w) * size_t(h) * 4);
    read(0, 0, w, h, 0x1908 /*GL_RGBA*/, 0x1401 /*GL_UNSIGNED_BYTE*/, px.data());
    stbi_flip_vertically_on_write(1);
    stbi_write_png(path, w, h, 4, px.data(), w * 4);
}

int main(int argc, char** argv) {
    const char* shot = nullptr;
    int shot_frames = 0;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--screenshot") && i + 1 < argc) shot = argv[++i];
        else if (!std::strcmp(argv[i], "--frames") && i + 1 < argc) shot_frames = std::atoi(argv[++i]);
    }
    if (!glfwInit()) { std::fprintf(stderr, "glfwInit failed\n"); return 1; }
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
    GLFWwindow* win = glfwCreateWindow(1600, 960, "TickScope Live", nullptr, nullptr);
    if (!win) { std::fprintf(stderr, "window creation failed\n"); return 1; }
    glfwMakeContextCurrent(win);
    glfwSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImPlot::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    float xs = 1, ys = 1;
    glfwGetWindowContentScale(win, &xs, &ys);
    int fbw, fbh, ww, wh;
    glfwGetFramebufferSize(win, &fbw, &fbh);
    glfwGetWindowSize(win, &ww, &wh);
    const float fb_scale = ww ? float(fbw) / float(ww) : 1.0f;   // macOS: 2 on Retina, layout stays in points
    const float ui = std::max(1.0f, xs / fb_scale);              // extra UI scale on high-DPI Linux/Windows
    const float font_px = 15.0f * ui;
    const char* fonts[] = {"/System/Library/Fonts/SFNSMono.ttf", "/System/Library/Fonts/Menlo.ttc",
                           "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
                           "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf"};
    bool loaded = false;
    for (const char* fpath : fonts) {
        if (FILE* fh = std::fopen(fpath, "rb")) {
            std::fclose(fh);
            ImFontConfig cfg;
            cfg.RasterizerDensity = fb_scale;       // crisp text on Retina
            if (io.Fonts->AddFontFromFileTTF(fpath, font_px, &cfg)) { loaded = true; break; }
        }
    }
    if (!loaded) { ImFontConfig cfg; cfg.SizePixels = font_px; io.Fonts->AddFontDefault(&cfg); }
    apply_theme(ui);
    ImGui_ImplGlfw_InitForOpenGL(win, true);
    ImGui_ImplOpenGL3_Init("#version 150");

    using ClearColor = void (*)(float, float, float, float);
    using Clear = void (*)(unsigned);
    using Viewport = void (*)(int, int, int, int);
    auto gl_clear_color = reinterpret_cast<ClearColor>(glfwGetProcAddress("glClearColor"));
    auto gl_clear = reinterpret_cast<Clear>(glfwGetProcAddress("glClear"));
    auto gl_viewport = reinterpret_cast<Viewport>(glfwGetProcAddress("glViewport"));

    Feed feed;
    History hist;
    uint32_t last_day = UINT32_MAX;
    std::string last_book;
    int frame = 0;
    const auto t_start = std::chrono::steady_clock::now();

    while (!glfwWindowShouldClose(win)) {
        glfwPollEvents();
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start).count();
        feed.poll(now);
        if (feed.st.day != last_day || last_book != feed.st.book) {   // new day or book: start the charts over
            if (feed.st.day != last_day) hist.clear();
            hist.suppress_flash = true;
            last_day = feed.st.day;
            last_book = feed.st.book;
        }
        hist.update(feed, now);

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        const ImGuiViewport* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(vp->WorkPos);
        ImGui::SetNextWindowSize(vp->WorkSize);
        ImGui::Begin("TickScope", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                               ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
        top_bar(feed, ui);
        ImGui::Spacing();

        const float footer_h = ImGui::GetFrameHeightWithSpacing();
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const float body_h = avail.y - footer_h;
        const float left_w = avail.x * 0.47f;
        ImGui::BeginChild("left", ImVec2(left_w, body_h), ImGuiChildFlags_Borders);
        ladder(*feed.book, hist, now, ui);
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild("right", ImVec2(0, body_h), ImGuiChildFlags_None);
        {
            const float rh = ImGui::GetContentRegionAvail().y;
            const float title = ImGui::GetTextLineHeightWithSpacing();
            ImGui::BeginChild("price", ImVec2(0, rh * 0.42f), ImGuiChildFlags_Borders);
            price_chart(hist, feed.st, ImGui::GetContentRegionAvail().y - title);
            ImGui::EndChild();
            ImGui::BeginChild("depth", ImVec2(0, rh * 0.22f), ImGuiChildFlags_Borders);
            depth_chart(*feed.book, ImGui::GetContentRegionAvail().y - title);
            ImGui::EndChild();
            ImGui::BeginChild("latency", ImVec2(0, 0), ImGuiChildFlags_Borders);
            latency_panel(feed, hist, ui);
            ImGui::EndChild();
        }
        ImGui::EndChild();
        footer(feed, hist);
        ImGui::End();

        ImGui::Render();
        glfwGetFramebufferSize(win, &fbw, &fbh);
        gl_viewport(0, 0, fbw, fbh);
        gl_clear_color(BG.x, BG.y, BG.z, 1.0f);
        gl_clear(0x00004000 /*GL_COLOR_BUFFER_BIT*/);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        if (shot && ++frame >= shot_frames) {
            save_png(shot, fbw, fbh);
            break;
        }
        glfwSwapBuffers(win);
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImPlot::DestroyContext();
    ImGui::DestroyContext();
    glfwDestroyWindow(win);
    glfwTerminate();
    if (feed.sh) L::close_shared(feed.sh, false);
    return 0;
}
