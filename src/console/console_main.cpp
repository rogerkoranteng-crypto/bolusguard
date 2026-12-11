// bgconsole: the clinician/engineer console.
//
//   bgconsole                                   live: query bolusguard, show what it decided
//   bgconsole --sim S.scn --data DIR [--play SECONDS]   watch a scenario run in the simulator
//   bgconsole --sim S.scn --data DIR --shot out.png [--at MIN]   render one frame to PNG
//
// Live mode talks to bolusguard only through MT_QUERY / MT_ACK; the security policy gives the
// console no way to command the pump or the supervisor.
#include <SDL.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "../apps/common.h"
#include "ipc.h"
#include "rt.h"
#include "sim.h"
#include "strip_view.h"
#include "wire.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

using namespace bg;

namespace {

#ifndef BG_FONT_DIR
#define BG_FONT_DIR "/usr/share/bolusguard/fonts"
#endif

struct SimSource {
    Scenario sc;
    Recording rec;
    SimResult res;
};

bool run_scenario(const std::string& data, const std::string& path, SimSource& out) {
    std::string err;
    if (!load_scenario(path, out.sc, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return false; }
    if (!load_recording(data + "/replay/" + out.sc.recording + ".csv", out.rec, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return false; }
    Policy pol;
    if (!policy_for(data + "/profiles/" + out.sc.recording + ".prof", out.sc, pol, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return false; }
    SimOptions o;
    o.speed = out.sc.speed;
    o.controller.isf_mgdl_per_u = pol.isf_mgdl_per_u;
    o.controller.icr_g_per_u = pol.icr_g_per_u;
    o.controller.target_mgdl = pol.target_mgdl;
    o.controller.dia_min = pol.dia_min;
    o.controller.peak_min = pol.peak_min;
    out.res = run_sim(out.sc, out.rec, pol, o);
    return true;
}

// The view at window minute `at`, built only from what had happened by then.
void view_at(const SimSource& s, int32_t at, bgc::ViewData& v) {
    v.samples.clear();
    v.events.clear();
    v.origin_min = s.sc.start_min;
    v.now_min = s.sc.start_min + at;
    v.patient = s.sc.recording;
    for (size_t i = 0; i < s.res.trace.size(); ++i) {
        const TracePoint& t = s.res.trace[i];
        if (t.minute > at) break;
        v.samples.push_back(bgc::Sample{s.sc.start_min + t.minute, t.cgm_mgdl, t.iob_cu, t.basal_cuh, t.mode});
        v.status = s.res.snapshots[i];
        v.have_status = true;
        v.connected = v.status.mode != 255;
    }
    const int64_t cut = (static_cast<int64_t>(s.sc.start_min) + at + 1) * 60000;
    for (const AuditEvent& e : s.res.record.events)
        if (e.therapy_ms < cut) v.events.push_back(e);
    v.controller_line = (v.status.flags & SF_CONTROLLER_OK) ? "Controller connected" : "Controller not trusted";
    if (v.status.restarts_in_window > 1) v.controller_line += ", " + std::to_string(v.status.restarts_in_window) + " restarts in the last minute";
}

bool save_png(SDL_Surface* s, const std::string& path) {
    SDL_Surface* rgb = SDL_ConvertSurfaceFormat(s, SDL_PIXELFORMAT_RGB24, 0);
    if (!rgb) return false;
    const int ok = stbi_write_png(path.c_str(), rgb->w, rgb->h, 3, rgb->pixels, rgb->pitch);
    SDL_FreeSurface(rgb);
    return ok != 0;
}

struct Live {
    std::unique_ptr<plat::Client> c;
    uint32_t since = 0;
    int64_t boot = 0;
    uint32_t qseq = 1;
    int64_t last_sample_min = -1;
    bool poll(bgc::ViewData& v) {
        if (!c) c = plat::Client::open("bolusguard");
        if (!c) { v.connected = false; return false; }
        static unsigned char buf[sizeof(QueryReplyHeader) + 64 * sizeof(AuditEvent)];
        for (int round = 0; round < 8; ++round) {
            QueryMsg q{};
            q.since_event = since;
            q.max_events = 64;
            seal(q.h, MT_QUERY, qseq++, sizeof q);
            const int n = c->send(&q, sizeof q, buf, sizeof buf);
            if (n < static_cast<int>(sizeof(QueryReplyHeader))) { c.reset(); v.connected = false; return false; }
            QueryReplyHeader h;
            std::memcpy(&h, buf, sizeof h);
            if (h.status.started_wall_ms != boot) {
                if (boot != 0) since = 0;
                boot = h.status.started_wall_ms;
                if (since == 0 && round == 0 && !v.events.empty()) continue;
            }
            const AuditEvent* ev = reinterpret_cast<const AuditEvent*>(buf + sizeof h);
            for (uint32_t i = 0; i < h.count; ++i) v.events.push_back(ev[i]);
            if (h.count) since = ev[h.count - 1].id;
            v.status = h.status;
            v.have_status = true;
            v.connected = true;
            if (h.count < 64) break;
        }
        if (v.events.size() > 400) v.events.erase(v.events.begin(), v.events.begin() + static_cast<long>(v.events.size() - 400));
        const int32_t m = static_cast<int32_t>(v.status.therapy_ms / 60000);
        if (v.samples.empty()) v.origin_min = m;
        if (m != last_sample_min) {
            v.samples.push_back(bgc::Sample{m, (v.status.flags & SF_SENSOR_FRESH) ? v.status.cgm_mgdl : -1, v.status.iob_cu,
                                            v.status.effective_basal_cuh, v.status.mode});
            last_sample_min = m;
            if (v.samples.size() > 2000) v.samples.erase(v.samples.begin());
        }
        v.now_min = m;
        v.controller_line = (v.status.flags & SF_CONTROLLER_OK) ? "Controller connected" : "Controller not trusted";
        if (v.status.restarts_in_window > 1)
            v.controller_line += ", " + std::to_string(v.status.restarts_in_window) + " restarts in the last minute";
        return true;
    }
    void ack() {
        if (!c) return;
        AckMsg a{};
        a.operator_id = 1;
        seal(a.h, MT_ACK, qseq++, sizeof a);
        SimpleReply r{};
        c->send(&a, sizeof a, &r, sizeof r);
    }
};

}  // namespace

int main(int argc, char** argv) {
    const app::Args args = app::parse_args(argc, argv);
    if (args.has("run")) plat::set_run_dir(args.str("run").c_str());
    const int W = static_cast<int>(args.num("w", 1280)), H = static_cast<int>(args.num("h", 720));
    const std::string fonts = args.str("fonts", BG_FONT_DIR);
    const std::string data = args.str("data", "data");

    SimSource sim;
    const bool use_sim = args.has("sim");
    if (use_sim && !run_scenario(data, args.str("sim"), sim)) return 2;

    if (args.has("shot")) {
        SDL_Surface* surf = SDL_CreateRGBSurfaceWithFormat(0, W, H, 32, SDL_PIXELFORMAT_ARGB8888);
        SDL_Renderer* r = SDL_CreateSoftwareRenderer(surf);
        bgc::Fonts f;
        if (!r || !f.load(r, fonts)) { std::fprintf(stderr, "bgconsole: renderer or fonts (%s) failed\n", fonts.c_str()); return 2; }
        bgc::ViewData v;
        if (!use_sim) { std::fprintf(stderr, "--shot needs --sim\n"); return 2; }
        view_at(sim, static_cast<int32_t>(args.num("at", sim.sc.length_min)), v);
        bgc::Hits hits;
        bgc::render(r, f, v, W, H, hits);
        SDL_RenderPresent(r);
        const bool ok = save_png(surf, args.str("shot"));
        SDL_DestroyRenderer(r);
        SDL_FreeSurface(surf);
        return ok ? 0 : 1;
    }

    if (SDL_Init(SDL_INIT_VIDEO) != 0) { std::fprintf(stderr, "SDL_Init: %s\n", SDL_GetError()); return 1; }
    SDL_Window* win = SDL_CreateWindow("bolusguard", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, W, H, SDL_WINDOW_SHOWN);
    if (!win) { std::fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError()); return 1; }
    SDL_Renderer* r = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!r) r = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    bgc::Fonts f;
    if (!r || !f.load(r, fonts)) { std::fprintf(stderr, "bgconsole: fonts not found in %s\n", fonts.c_str()); return 2; }

    bgc::ViewData v;
    Live live;
    bgc::Hits hits;
    const int64_t play_ms = args.num("play", 40) * 1000;
    const int64_t t_start = plat::now_wall_ms();
    int64_t last_poll = 0;
    bool quit = false;
    while (!quit) {
        SDL_Event e;
        bool ack = false;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) quit = true;
            if (e.type == SDL_KEYDOWN && (e.key.keysym.sym == SDLK_ESCAPE || e.key.keysym.sym == SDLK_q)) quit = true;
            if (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_a) ack = true;
            if (e.type == SDL_MOUSEBUTTONDOWN) {
                const SDL_Point p{e.button.x, e.button.y};
                if (SDL_PointInRect(&p, &hits.ack)) ack = true;
            }
        }
        const int64_t now = plat::now_wall_ms();
        if (use_sim) {
            const double frac = std::min(1.0, static_cast<double>(now - t_start) / static_cast<double>(play_ms));
            view_at(sim, static_cast<int32_t>(frac * sim.sc.length_min), v);
        } else {
            if (ack) live.ack();
            if (now - last_poll >= 100) { live.poll(v); last_poll = now; }
        }
        bgc::render(r, f, v, W, H, hits);
        SDL_RenderPresent(r);
        SDL_Delay(16);
    }
    SDL_DestroyRenderer(r);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
