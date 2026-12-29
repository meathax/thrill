/* What our layers show, tick by tick, for a comparison of two players of one match or of a
 * match that goes back with one that does not. A tick that is played again takes the place
 * of what stood there. Debug server only: tk_timeline_log on | off | write FILE. */
#if defined(PSX_HAS_GAME_DISPATCH)
#include "../remaster/tk_effects_live.h"
#include "../remaster/tk_frame_tag.h"
#include "../remaster/tk_front_live.h"
#include "../remaster/tk_hud_live.h"
#include "../remaster/tk_light_live.h"
#include "../remaster/tk_words_live.h"
#include "mod_plugins.h"
#include "psx_title_gore.h"
#include "psx_title_rollback.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>

namespace {
std::atomic<bool> g_on{false};
std::mutex g_mu;
std::map<uint32_t, std::string> g_line;

template <class... A> void add(std::string &o, const char *form, A... a) { char b[256]; std::snprintf(b, sizeof b, form, a...); o += b; }
std::string line() {
    std::string o;
    for (const int y : {0, 256}) {
        const uint32_t tag = psx_title_present_tag(y);
        float box[TK_FRAME_LETTERS][4];
        add(o, "| %s light %.3f letters %d", tag ? "scene" : "none", tk_frame_light(tag, -1), tk_frame_letters(tag, box));
        if (const auto f = tklight::light_frame(tag)) {
            add(o, " room %d %.4f %.4f %.4f who", f->stage, f->view_t[0], f->view_t[1], f->view_t[2]);
            for (const auto &a : f->actor) if (a.live) add(o, " %.3f", a.pose[0].t.x);
        }
        if (const auto f = tkfx::frame(tag)) { add(o, " fx %d", (int)f->sprites.size()); for (const auto &s : f->sprites) add(o, " %d.%d", s.kind, s.anim); }
        if (const auto f = tkhud::frame(tag)) for (const auto &p : f->panel) if (p.on) add(o, " hud %d %.3f %.3f %d %.2f", p.fighter, p.now, p.late, p.combo, p.combo_light);
        if (const auto f = tkwords::frame(tag)) { tkwords::Frame c = *f; c.flip = 0; o += " words " + tkwords::to_json(c); }
    }
    return o;
}
int command(const char *args, char *reply, int cap) {
    const std::string a = args ? args : "";
    std::lock_guard<std::mutex> l(g_mu);
    if (a == "on") { g_line.clear(); g_on.store(true); }
    else if (a == "off") g_on.store(false);
    else if (a.compare(0, 6, "write ") == 0) if (std::FILE *f = std::fopen(a.c_str() + 6, "wb")) { for (const auto &q : g_line) std::fprintf(f, "%u %s\n", q.first, q.second.c_str()); std::fclose(f); }
    return std::snprintf(reply, (size_t)(cap > 0 ? cap : 0), "%s %d ticks", g_on.load() ? "on" : "off", (int)g_line.size());
}
} // namespace
extern "C" void tk_timeline_log_tick(void) {
    if (!g_on.load(std::memory_order_relaxed)) return;
    std::string s = line();
    std::lock_guard<std::mutex> l(g_mu);
    g_line[psx_title_tick()] = std::move(s);
}
PSX_MOD_CONSTRUCTOR(tk_register_timeline_log) {
    (void)psx_mod_register_command("tk_timeline_log", command);
}
#endif
