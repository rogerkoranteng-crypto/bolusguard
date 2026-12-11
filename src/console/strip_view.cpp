#include "strip_view.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>

#include "rules.h"
#include "supervisor.h"
#include "wire.h"

#include "pen.h"

namespace bgc {

using namespace ui;

bool Fonts::load(SDL_Renderer* r, const std::string& dir) {
    const std::string reg = dir + "/FiraSans-Regular.ttf";
    const std::string bld = dir + "/FiraSans-SemiBold.ttf";
    return small.load(r, reg, 14) && body.load(r, reg, 17) && bold.load(r, bld, 17) && label.load(r, bld, 13) &&
           big.load(r, bld, 28) && huge.load(r, bld, 50);
}

void render(SDL_Renderer* r, const Fonts& f, const ViewData& d, int W, int H, Hits& hits) {
    hits.ack = SDL_Rect{0, 0, 0, 0};
    fill(r, SDL_Rect{0, 0, W, H}, kPaper);
    const bg::StatusSnapshot& s = d.status;
    const bg::Mode mode = static_cast<bg::Mode>(s.mode);

    // ---- header -------------------------------------------------------------------------------
    const int hdr_h = 112;
    fill(r, SDL_Rect{0, 0, W, hdr_h}, kPaperDeep);
    line(r, 0, static_cast<float>(hdr_h), static_cast<float>(W), static_cast<float>(hdr_h), 1.5f, kGrid);
    const bool basal_only = mode == bg::Mode::Running && (s.alarms & bg::AL_CRASH_LOOP);
    const ModeLook ml = !d.connected ? ModeLook{"NO SUPERVISOR", kRed} : basal_only ? ModeLook{"BASAL ONLY", kAmber} : mode_look(mode);
    fill(r, SDL_Rect{0, 0, 10, hdr_h}, ml.col);
    f.label.draw(r, 36, 18, "BOLUSGUARD", kMuted);
    f.big.draw(r, 36, 36, ml.word, ml.col);
    std::string why;
    char b[160];
    if (!d.connected) why = "Supervisor not reachable. Treat delivery as unknown.";
    else if (basal_only) why = "Controller keeps crashing. Basal continues; boluses refused until acknowledged.";
    else if (mode == bg::Mode::Running) why = "Insulin is delivered as the controller asks, inside the limits.";
    else if (mode == bg::Mode::LowSuspend) {
        std::snprintf(b, sizeof b, "Glucose %d mg/dL%s. Basal held until it recovers.", s.cgm_mgdl,
                      s.predicted_mgdl >= 0 && s.predicted_mgdl < s.cgm_mgdl ? " and falling" : "");
        why = b;
    } else if (mode == bg::Mode::Holdover) {
        std::snprintf(b, sizeof b, "Dose controller lost. Last basal continues for %d more min.", s.holdover_left_min);
        why = b;
    } else if (mode == bg::Mode::Stopped) why = "No insulin is going in. Check the patient, then acknowledge.";
    else why = "Waiting for the dose controller to connect.";
    f.body.draw(r, 36, 74, why, kInk);

    // glucose now
    const int gx = W - 560;
    f.label.draw(r, gx, 18, "GLUCOSE", kMuted);
    if (s.cgm_mgdl > 0 && (s.flags & bg::SF_SENSOR_FRESH)) {
        const std::string g = std::to_string(s.cgm_mgdl);
        const SDL_Color gc = s.cgm_mgdl <= 70 ? kRed : s.cgm_mgdl > 250 ? kAmber : kInk;
        const int gw = f.huge.draw(r, gx - 4, 28, g, gc);
        f.small.draw(r, gx + gw + 4, 62, "mg/dL", kMuted);
        // trend arrow from the 30-minute prediction
        if (s.predicted_mgdl > 0) {
            const float delta = static_cast<float>(s.predicted_mgdl - s.cgm_mgdl);
            const float ang = std::max(-1.2f, std::min(1.2f, -delta / 60.0f));
            const float cx = static_cast<float>(gx + gw + 70), cy = 54;
            const float ex = cx + 18 * std::cos(ang), ey = cy + 18 * std::sin(ang);
            line(r, cx - 14 * std::cos(ang), cy - 14 * std::sin(ang), ex, ey, 3.5f, gc);
            const float hx = std::cos(ang), hy = std::sin(ang);
            triangle(r, SDL_FPoint{ex + 9 * hx, ey + 9 * hy}, SDL_FPoint{ex - 6 * hy, ey + 6 * hx}, SDL_FPoint{ex + 6 * hy, ey - 6 * hx}, gc);
            std::snprintf(b, sizeof b, "%d in 30 min", s.predicted_mgdl);
            f.small.draw(r, gx + gw + 4, 80, b, kMuted);
        }
    } else {
        f.big.draw(r, gx, 40, "no reading", kRed);
    }

    // on board, basal
    const int ox = W - 300;
    f.label.draw(r, ox, 18, "ON BOARD", kMuted);
    f.big.draw(r, ox, 36, units(s.iob_cu), kInk);
    f.label.draw(r, ox + 150, 18, "BASAL", kMuted);
    if (s.effective_basal_cuh > 0) f.big.draw(r, ox + 150, 36, units(s.effective_basal_cuh) + "/h", kTeal);
    else f.big.draw(r, ox + 150, 36, "held", kAmber);
    if (s.prescribed_basal_cuh != s.effective_basal_cuh && s.prescribed_basal_cuh > 0) {
        f.small.draw(r, ox + 150, 74, "asked " + units(s.prescribed_basal_cuh) + "/h", kMuted);
    }

    const int ledger_w = 380;
    fill(r, SDL_Rect{W - ledger_w - 32, hdr_h + 1, ledger_w + 32, H - hdr_h}, kPaperDeep);

    // ---- alarm band -------------------------------------------------------------------------------
    int top = hdr_h + 12;
    const uint32_t al = s.alarms;
    if (d.connected && al) {
        std::string msg;
        SDL_Color bc = kRed;
        std::vector<bg::Rule> about;  // which events can explain this band
        using bg::Rule;
        if (al & bg::AL_STOPPED) {
            msg = "Insulin delivery stopped";
            about = {Rule::PumpRunaway, Rule::HoldoverExpired, Rule::MalformedBurst, Rule::PumpUnreachable};
        } else if (al & bg::AL_PUMP_FAULT) { msg = "Pump fault"; about = {Rule::PumpRunaway, Rule::PumpUnreachable}; }
        else if (al & bg::AL_CRASH_LOOP) { msg = "Dose controller is crash-looping; basal kept running"; about = {Rule::CrashLoop}; }
        else if (al & bg::AL_CONTROLLER_LOST) { msg = "Dose controller not running"; bc = kSlate; about = {Rule::ControllerSilent, Rule::ControllerDied}; }
        else if (al & bg::AL_LOW_GLUCOSE) {
            // Say the glucose now, not the reading that first raised the alarm.
            char gb[64];
            if (s.cgm_mgdl > 0 && (s.flags & bg::SF_SENSOR_FRESH)) std::snprintf(gb, sizeof gb, "Low glucose: %d mg/dL now", s.cgm_mgdl);
            else std::snprintf(gb, sizeof gb, "Low glucose; no current reading");
            msg = gb;
            bc = kAmber;
        }
        else if (al & bg::AL_SUSPEND_LONG) { msg = "Suspend reached its time limit: check glucose by fingerstick"; bc = kAmber; }
        else if (al & bg::AL_SENSOR_LOST) { msg = "No glucose readings"; bc = kAmber; about = {Rule::SensorLost}; }
        for (auto it = d.events.rbegin(); it != d.events.rend() && !about.empty(); ++it) {
            const bool alarm_or_act = it->kind == static_cast<uint16_t>(bg::EventKind::Alarm) ||
                                      it->kind == static_cast<uint16_t>(bg::EventKind::Delivery);
            if (!alarm_or_act || std::strstr(it->text, "clinician must check") != nullptr) continue;
            if (std::find(about.begin(), about.end(), static_cast<bg::Rule>(it->rule)) == about.end()) continue;
            msg += std::string(". ") + it->text;
            break;
        }
        const SDL_Rect band{24, top, W - 48, 44};
        fill(r, band, bc);
        f.bold.draw(r, band.x + 16, band.y + 12, msg.size() > 110 ? msg.substr(0, 110) : msg, kWhite);
        if (al & (bg::AL_STOPPED | bg::AL_CRASH_LOOP | bg::AL_SUSPEND_LONG | bg::AL_PUMP_FAULT)) {
            const SDL_Rect btn{band.x + band.w - 170, band.y + 6, 160, 32};
            fill(r, btn, kWhite);
            const std::string t = "Acknowledge";
            f.bold.draw(r, btn.x + (btn.w - f.bold.width(t)) / 2, btn.y + 6, t, bc);
            hits.ack = btn;
        }
        top += 56;
    }

    // ---- chart --------------------------------------------------------------------------------------
    const int cx0 = 72, cx1 = W - ledger_w - 48;
    const int gy0 = top + 22, gy1 = H - 210;
    const int ly0 = gy1 + 26, ly1 = H - 84;
    const int span = 360;  // six hours on screen
    const int32_t tmax = std::max(d.now_min + 30, d.origin_min + 90);  // room for the 30-minute forecast
    const int32_t tmin = std::max(d.origin_min, tmax - span);
    const int32_t tspan = std::max(60, tmax - tmin);
    auto X = [&](int32_t m) { return static_cast<float>(cx0) + static_cast<float>(m - tmin) * (cx1 - cx0) / tspan; };
    auto Y = [&](int32_t g) {
        const int32_t gg = std::max(40, std::min(400, g));
        return static_cast<float>(gy1) - static_cast<float>(gg - 40) * (gy1 - gy0) / 360.0f;
    };

    // bands and grid
    fill(r, SDL_Rect{cx0, static_cast<int>(Y(180)), cx1 - cx0, static_cast<int>(Y(70) - Y(180))}, kSage);
    fill(r, SDL_Rect{cx0, static_cast<int>(Y(70)), cx1 - cx0, static_cast<int>(Y(40) - Y(70))}, kRose);
    // Consensus CGM thresholds (54, 70, 180, 250 mg/dL) plus the top of the scale.
    for (int g : {54, 70, 180, 250, 400}) {
        line(r, static_cast<float>(cx0), Y(g), static_cast<float>(cx1), Y(g), g == 70 || g == 180 ? 1.2f : 0.8f, kGrid);
        const std::string t = std::to_string(g);
        f.small.draw(r, cx0 - 10 - f.small.width(t), static_cast<int>(Y(g)) - 9, t, g == 70 ? kRed : kMuted);
    }
    f.label.draw(r, cx0, gy0 - 18, "GLUCOSE mg/dL", kMuted);
    for (int32_t m = d.origin_min + ((tmin - d.origin_min + 59) / 60) * 60; m <= tmax; m += 60) {
        const float x = X(m);
        line(r, x, static_cast<float>(gy0), x, static_cast<float>(ly1), 0.8f, kGrid);
        const std::string t = clock_of(m - d.origin_min);
        f.small.draw(r, static_cast<int>(x) - f.small.width(t) / 2, ly1 + 6, t, kMuted);
    }

    // delivery state shading on the insulin lane
    f.label.draw(r, cx0, ly0 - 20, "INSULIN", kMuted);
    {
        const std::string sc = "bars: bolus, full height 10 U     line: basal, top 4 U/h";
        f.small.draw(r, cx1 - f.small.width(sc), ly0 - 20, sc, kMuted);
    }
    const SDL_Rect lane{cx0, ly0, cx1 - cx0, ly1 - ly0};
    fill(r, lane, kPaperDeep);
    for (size_t i = 0; i < d.samples.size(); ++i) {
        const Sample& sm = d.samples[i];
        if (sm.minute < tmin || sm.minute > tmax) continue;
        const bg::Mode m = static_cast<bg::Mode>(sm.mode);
        const bool down = sm.mode == 255;  // no supervisor running (simulator trace)
        if (!down && (m == bg::Mode::Running || m == bg::Mode::Starting)) continue;
        size_t j = i;
        while (j + 1 < d.samples.size() && d.samples[j + 1].mode == sm.mode && d.samples[j + 1].minute <= tmax) ++j;
        const int xa = static_cast<int>(X(sm.minute)), xb = static_cast<int>(X(d.samples[j].minute + 1));
        const SDL_Color hc = down ? kRed : m == bg::Mode::LowSuspend ? kAmber : m == bg::Mode::Holdover ? kSlate : kRed;
        SDL_Rect rc{xa, ly0, std::max(2, xb - xa), ly1 - ly0};
        hatch(r, rc, SDL_Color{hc.r, hc.g, hc.b, 90}, 7);
        const char* word = down ? "no supervisor" : m == bg::Mode::LowSuspend ? "suspended" : m == bg::Mode::Holdover ? "holdover" : "stopped";
        if (xb - xa > f.label.width(word) + 8) f.label.draw(r, xa + 4, ly0 + 4, word, hc);
        i = j;
    }
    // basal: stepped line
    {
        float px = -1, py = -1;
        for (const Sample& sm : d.samples) {
            if (sm.minute < tmin || sm.minute > tmax) continue;
            const float x = X(sm.minute);
            const float y = static_cast<float>(ly1) - std::min(1.0f, sm.basal_cuh / 400.0f) * (ly1 - ly0) - 1;  // full lane = 4 U/h
            if (px >= 0) {
                line(r, px, py, x, py, 2.2f, kTeal);
                if (std::fabs(y - py) > 0.5f) line(r, x, py, x, y, 2.2f, kTeal);
            }
            px = x;
            py = y;
        }
    }
    // boluses: accepted as ink bars, refused as red outlines struck through
    for (const bg::AuditEvent& e : d.events) {
        if (e.cmd_kind != static_cast<uint16_t>(bg::CmdKind::Bolus) || e.a <= 0) continue;
        const int32_t m = static_cast<int32_t>(e.therapy_ms / 60000);
        if (m < tmin || m > tmax) continue;
        const bool ok = e.kind == static_cast<uint16_t>(bg::EventKind::Accept);
        const bool refused = e.kind == static_cast<uint16_t>(bg::EventKind::Veto) || e.kind == static_cast<uint16_t>(bg::EventKind::Reject);
        if (!ok && !refused) continue;
        const float x = X(m);
        const float hfrac = std::min(1.0f, e.a / 1000.0f);
        const int bh = std::max(6, static_cast<int>(hfrac * (ly1 - ly0 - 22)));
        SDL_Rect bar{static_cast<int>(x) - 5, ly1 - bh, 10, bh};
        if (ok) fill(r, bar, kInk);
        else {
            fill(r, bar, kPaper);
            frame(r, bar, kRed, 2);
            line(r, static_cast<float>(bar.x - 3), static_cast<float>(bar.y + bar.h), static_cast<float>(bar.x + bar.w + 3),
                 static_cast<float>(bar.y), 2.0f, kRed);
            if (e.a > 1000) dashed(r, x, static_cast<float>(bar.y - 2), x, static_cast<float>(bar.y - 14), 2, kRed, 3, 3);
        }
        const std::string t = units(e.a);
        f.label.draw(r, static_cast<int>(x) - f.label.width(t) / 2, bar.y - 17, t, ok ? kInk : kRed);
    }
    // alarms as red lines through the glucose chart
    for (const bg::AuditEvent& e : d.events) {
        if (e.kind != static_cast<uint16_t>(bg::EventKind::Alarm)) continue;
        const int32_t m = static_cast<int32_t>(e.therapy_ms / 60000);
        if (m < tmin || m > tmax) continue;
        const float x = X(m);
        dashed(r, x, static_cast<float>(gy0 + 14), x, static_cast<float>(gy1), 1.5f, SDL_Color{kRed.r, kRed.g, kRed.b, 160}, 5, 4);
        triangle(r, SDL_FPoint{x - 6, static_cast<float>(gy0 + 4)}, SDL_FPoint{x + 6, static_cast<float>(gy0 + 4)},
                 SDL_FPoint{x, static_cast<float>(gy0 + 14)}, kRed);
    }
    // glucose trace
    {
        float px = -1, py = -1;
        int32_t last_g = -1, last_m = -1000;
        for (const Sample& sm : d.samples) {
            if (sm.minute < tmin || sm.minute > tmax || sm.cgm_mgdl <= 0) continue;
            if (sm.cgm_mgdl == last_g && sm.minute - last_m < 15) continue;
            const float x = X(sm.minute), y = Y(sm.cgm_mgdl);
            if (px >= 0 && sm.minute - last_m <= 40) line(r, px, py, x, y, 2.6f, kInk);
            px = x;
            py = y;
            last_g = sm.cgm_mgdl;
            last_m = sm.minute;
        }
        if (px >= 0) {
            fill(r, SDL_Rect{static_cast<int>(px) - 4, static_cast<int>(py) - 4, 9, 9}, kInk);
            if (s.predicted_mgdl > 0 && (s.flags & bg::SF_SENSOR_FRESH)) {
                const float x2 = std::min(static_cast<float>(cx1), px + 30.0f * (cx1 - cx0) / tspan);
                dashed(r, px, py, x2, Y(s.predicted_mgdl), 2.0f, kMuted, 4, 4);
            }
        }
    }
    frame(r, SDL_Rect{cx0, gy0, cx1 - cx0, gy1 - gy0}, kGrid);

    // controller / sensor line
    f.small.draw(r, cx0, H - 46, d.controller_line, kMuted);

    // ---- decisions ledger ---------------------------------------------------------------------------
    const int lx = W - ledger_w - 16, lw = ledger_w - 24;
    int y = top;
    f.bold.draw(r, lx, y, "What bolusguard decided", kInk);
    y += 26;
    line(r, static_cast<float>(lx), static_cast<float>(y), static_cast<float>(lx + lw), static_cast<float>(y), 1, kGrid);
    y += 10;
    // Repeated decisions (the same sentence again and again) are shown once, newest, with a count.
    std::map<std::string, int> seen_count;
    for (const bg::AuditEvent& e : d.events) ++seen_count[std::to_string(e.kind) + e.text];
    std::map<std::string, bool> shown;
    for (auto it = d.events.rbegin(); it != d.events.rend() && y < H - 40; ++it) {
        const bg::AuditEvent& e = *it;
        const bg::EventKind k = static_cast<bg::EventKind>(e.kind);
        const bg::Rule rule = static_cast<bg::Rule>(e.rule);
        const std::string key = std::to_string(e.kind) + e.text;
        if (shown[key]) continue;
        shown[key] = true;
        if (k == bg::EventKind::Info && rule != bg::Rule::SupervisorRestarted) continue;
        if (k == bg::EventKind::Alarm && std::strstr(e.text, "clinician must check") != nullptr) continue;  // the band says it
        const char* tag = "";
        SDL_Color tc = kMuted;
        switch (k) {
            case bg::EventKind::Accept: tag = "ALLOWED"; tc = kGreen; break;
            case bg::EventKind::Veto: tag = "REFUSED"; tc = kRed; break;
            case bg::EventKind::Reject: tag = "REJECTED"; tc = kRed; break;
            case bg::EventKind::Alarm: tag = "ALARM"; tc = kRed; break;
            case bg::EventKind::Clear: tag = "CLEARED"; tc = kMuted; break;
            case bg::EventKind::Delivery: tag = "ACTED"; tc = kAmber; break;
            case bg::EventKind::Info: tag = "NOTE"; tc = kSlate; break;
        }
        const std::string tm = clock_of(static_cast<int32_t>(e.therapy_ms / 60000) - d.origin_min);
        f.small.draw(r, lx, y + 1, tm, kMuted);
        const int tx = lx + 52;
        const int tw = f.label.draw(r, tx, y + 2, tag, tc);
        std::string rw = rule_words(rule);
        const int times = seen_count[key];
        if (times > 1) rw += (rw.empty() ? "" : ", ") + std::to_string(times) + " times";
        if (!rw.empty()) f.small.draw(r, tx + tw + 8, y + 1, rw, kMuted);
        y += 20;
        const SDL_Color body = (k == bg::EventKind::Accept || k == bg::EventKind::Clear) ? kMuted : kInk;
        for (const std::string& ln : wrap(f.body, e.text, lw - 52)) {
            if (y > H - 40) break;
            f.body.draw(r, tx, y, ln, body);
            y += f.body.line_height() - 1;
        }
        y += 10;
    }
}

}  // namespace bgc
