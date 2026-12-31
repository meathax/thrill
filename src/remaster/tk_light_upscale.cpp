/* tk_light_upscale.cpp — see tk_light_upscale.h. */
#include "tk_light_upscale.h"
#include "tk_layer_files.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <type_traits>

namespace tkup {
namespace {
std::mutex g_mu;
State g_state;
Choice g_choice;
std::atomic<int> g_eased{0};
std::atomic<bool> g_asked{false};
std::atomic<int64_t> g_more{0};              /* until when (ms) unsettled() holds; ends by itself where no light is drawn any more */
int64_t clock_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
void more(bool on) { g_more.store(on ? clock_ms() + 700 : 0, std::memory_order_relaxed); }
void text(char (&to)[TK_UP_TEXT], const char *s) { std::snprintf(to, sizeof to, "%s", s); }

#if defined(_WIN32)
#define GLA __stdcall
using GLuint = unsigned; using GLenum = unsigned; using GLint = int; using GLsizei = int;

struct Door { bool ok = false; std::wstring dir; TkUpProbeFn probe = nullptr; TkUpOpenFn open = nullptr; TkUpRunFn run = nullptr; TkUpCloseFn close = nullptr; char why[TK_UP_TEXT] = ""; };
/* Loaded once and kept: what the vendors' drivers started in it does not like to be pulled away. */
const Door &door() {
    static const Door &d = *new Door([] {      /* never taken down: at the end of the program somebody may still be asking the card */
        Door o;
        const auto dir = tklayer::asset_dir("assets/upscalers/tk_upscale.dll");
        if (dir.empty()) { text(o.why, "assets/upscalers/tk_upscale.dll is missing."); return o; }
        std::error_code e; const auto full = std::filesystem::absolute(dir, e);
        o.dir = full.wstring();
        const HMODULE m = LoadLibraryExW((full / "tk_upscale.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!m) { std::snprintf(o.why, sizeof o.why, "tk_upscale.dll cannot be loaded (%lu).", GetLastError()); return o; }
        const auto get = [m](const char *n) { return reinterpret_cast<void *>(GetProcAddress(m, n)); };
        const auto abi = reinterpret_cast<TkUpAbiFn>(get("tk_up_abi"));
        o.probe = reinterpret_cast<TkUpProbeFn>(get("tk_up_probe")); o.open = reinterpret_cast<TkUpOpenFn>(get("tk_up_open")); o.run = reinterpret_cast<TkUpRunFn>(get("tk_up_run")); o.close = reinterpret_cast<TkUpCloseFn>(get("tk_up_close"));
        if (!abi || abi() != TK_UP_ABI || !o.probe || !o.open || !o.run || !o.close) { text(o.why, "tk_upscale.dll belongs to another version of the game."); return o; }
        o.ok = true; return o;
    }());
    return d;
}

/* Work beside the game. Not std::async: once exit() has begun, MinGW has given back what it keeps for the end of a
 * thread, and one that ends after that takes the program down. So: joined while the game runs (release() does it at the
 * end); one that is still at work when the program goes stays where it is and is ended with it. */
std::atomic<bool> g_ending{false};
template <class T> class Job {
public:
    Job() = default;
    template <class F> explicit Job(F f) : done_(std::make_shared<Done>()), thread_([d = done_, f = std::move(f)]() mutable { d->out = f(); d->there.store(true, std::memory_order_release); while (g_ending.load()) Sleep(INFINITE); }) {}
    Job(Job &&) = default;
    Job &operator=(Job &&o) { wait(); done_ = std::move(o.done_); thread_ = std::move(o.thread_); return *this; }
    ~Job() { if (!thread_.joinable()) return; g_ending = true; while (!ready()) Sleep(1); thread_.detach(); }      /* only what is static still has one */
    bool valid() const { return done_ != nullptr; }
    bool ready() const { return done_ && done_->there.load(std::memory_order_acquire); }
    void wait() { if (thread_.joinable()) thread_.join(); }
    T get() { wait(); T out = std::move(done_->out); done_.reset(); return out; }
private:
    struct Done { std::atomic<bool> there{false}; T out{}; };
    std::shared_ptr<Done> done_;
    std::thread thread_;
};
struct Nothing {};
struct Opened { TkUp *up = nullptr; TkUpShared shared{}; char why[TK_UP_TEXT] = ""; };
struct Key {
    int kind = 0, quality = 0, in_w = 0, in_h = 0, out_w = 0, out_h = 0;
    bool operator==(const Key &o) const { return kind == o.kind && quality == o.quality && in_w == o.in_w && in_h == o.in_h && out_w == o.out_w && out_h == o.out_h; }
};
struct Gl {
    void (GLA *GenTextures)(GLsizei, GLuint *); void (GLA *DeleteTextures)(GLsizei, const GLuint *); void (GLA *BindTexture)(GLenum, GLuint); void (GLA *ActiveTexture)(GLenum); void (GLA *TexParameteri)(GLenum, GLenum, GLint); GLenum (GLA *GetError)(); void (GLA *Flush)(); void (GLA *Finish)();
    void (GLA *GetUnsignedBytev)(GLenum, uint8_t *); void (GLA *CreateMemoryObjects)(GLsizei, GLuint *); void (GLA *DeleteMemoryObjects)(GLsizei, const GLuint *); void (GLA *MemoryObjectParameteriv)(GLuint, GLenum, const GLint *); void (GLA *ImportMemoryWin32Handle)(GLuint, uint64_t, GLenum, void *); void (GLA *TexStorageMem2D)(GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLuint, uint64_t);
    void (GLA *GenSemaphores)(GLsizei, GLuint *); void (GLA *DeleteSemaphores)(GLsizei, const GLuint *); void (GLA *ImportSemaphoreWin32Handle)(GLuint, GLenum, void *); void (GLA *SemaphoreParameterui64v)(GLuint, GLenum, const uint64_t *); void (GLA *SignalSemaphore)(GLuint, GLuint, const GLuint *, GLuint, const GLuint *, const GLenum *); void (GLA *WaitSemaphore)(GLuint, GLuint, const GLuint *, GLuint, const GLuint *, const GLenum *);
};
/* Render thread only. */
struct Side {
    Gl gl{}; int gl_ok = 0;                  /* 0 not looked, 1 there, -1 not */
    Job<Opened> next; Key next_is;   /* on its way */
    Job<Nothing> last;                  /* one that is being put away */
    TkUp *up = nullptr; Key is; GLuint tex[TK_UP_PICTURES] = {}, mem[TK_UP_PICTURES] = {}, sem = 0; uint64_t value = 0;
    Key bad; char bad_why[TK_UP_TEXT] = "";  /* what did not work: not tried again before something changes */
    Key seen; double since = 0; bool fresh = true;
    int taken = 0;                           /* pictures since it started, up to a full turn of the jitter */
};
Side &side() { static Side s; return s; }
Job<Nothing> &asking() { static Job<Nothing> f; return f; }

bool functions(Side &s, void *(*proc)(const char *)) {
    if (s.gl_ok) return s.gl_ok > 0;
    bool ok = true;
    const auto get = [&](auto &f, const char *n) { f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(proc(n)); ok = ok && f; };
    Gl &g = s.gl;
    get(g.GenTextures, "glGenTextures"); get(g.DeleteTextures, "glDeleteTextures"); get(g.BindTexture, "glBindTexture"); get(g.ActiveTexture, "glActiveTexture"); get(g.TexParameteri, "glTexParameteri"); get(g.GetError, "glGetError"); get(g.Flush, "glFlush"); get(g.Finish, "glFinish");
    get(g.GetUnsignedBytev, "glGetUnsignedBytevEXT"); get(g.CreateMemoryObjects, "glCreateMemoryObjectsEXT"); get(g.DeleteMemoryObjects, "glDeleteMemoryObjectsEXT"); get(g.MemoryObjectParameteriv, "glMemoryObjectParameterivEXT"); get(g.ImportMemoryWin32Handle, "glImportMemoryWin32HandleEXT"); get(g.TexStorageMem2D, "glTexStorageMem2DEXT");
    get(g.GenSemaphores, "glGenSemaphoresEXT"); get(g.DeleteSemaphores, "glDeleteSemaphoresEXT"); get(g.ImportSemaphoreWin32Handle, "glImportSemaphoreWin32HandleEXT"); get(g.SemaphoreParameterui64v, "glSemaphoreParameterui64vEXT"); get(g.SignalSemaphore, "glSignalSemaphoreEXT"); get(g.WaitSemaphore, "glWaitSemaphoreEXT");
    s.gl_ok = ok ? 1 : -1;
    return ok;
}
void close_handles(TkUpShared &q) { for (void *&h : q.picture) if (h) { CloseHandle(h); h = nullptr; } if (q.fence) { CloseHandle(q.fence); q.fence = nullptr; } }
void tell(const Side &s) {
    std::lock_guard<std::mutex> l(g_mu);
    g_state.on = s.up != nullptr; g_state.starting = s.next.valid();
    if (!s.up) g_state.name[0] = 0;
    g_state.in_w = s.is.in_w; g_state.in_h = s.is.in_h; g_state.out_w = s.is.out_w; g_state.out_h = s.is.out_h;
    text(g_state.why, s.bad_why);
}
void gone_wrong(Side &s, const Key &k, const char *why) {
    s.bad = k; text(s.bad_why, why);
    std::fprintf(stdout, "thrillkill upscaler: %s\n", why);
}
/* OpenGL lets go first, then the other side is closed in the background: it waits for the card. */
void drop(Side &s, bool lost) {
    if (!s.up) return;
    if (!lost) {
        Gl &g = s.gl;
        g.DeleteTextures(TK_UP_PICTURES, s.tex); g.DeleteMemoryObjects(TK_UP_PICTURES, s.mem); g.DeleteSemaphores(1, &s.sem); g.Finish();
    }
    std::memset(s.tex, 0, sizeof s.tex); std::memset(s.mem, 0, sizeof s.mem); s.sem = 0;
    if (s.last.valid()) s.last.wait();
    s.last = Job<Nothing>([u = s.up] { door().close(u); return Nothing{}; });
    s.up = nullptr; s.is = {};
}
bool take(Side &s, Opened &o) {
    Gl &g = s.gl;
    while (g.GetError()) {}
    static const GLenum fmt[TK_UP_PICTURES] = {0x881A, 0x822E, 0x822F, 0x881A};      /* RGBA16F, R32F, RG16F, RGBA16F */
    const GLint one = 1; const Key &k = s.next_is;
    g.CreateMemoryObjects(TK_UP_PICTURES, s.mem); g.GenTextures(TK_UP_PICTURES, s.tex); g.GenSemaphores(1, &s.sem); g.ActiveTexture(0x84C0);
    for (int i = 0; i < TK_UP_PICTURES; ++i) {
        const bool out = i == TK_UP_OUT;
        g.MemoryObjectParameteriv(s.mem[i], 0x9581, &one); g.ImportMemoryWin32Handle(s.mem[i], o.shared.bytes[i], 0x958A, o.shared.picture[i]);
        g.BindTexture(0x0DE1, s.tex[i]); g.TexStorageMem2D(0x0DE1, 1, fmt[i], out ? k.out_w : k.in_w, out ? k.out_h : k.in_h, s.mem[i], 0);
        for (const GLenum q : {0x2801u, 0x2800u}) g.TexParameteri(0x0DE1, q, 0x2600);
        for (const GLenum q : {0x2802u, 0x2803u}) g.TexParameteri(0x0DE1, q, 0x812F);
    }
    g.BindTexture(0x0DE1, 0);
    g.ImportSemaphoreWin32Handle(s.sem, 0x9594, o.shared.fence);
    const GLenum e = g.GetError();
    g.Finish(); close_handles(o.shared);      /* the driver has a thread of its own that may only now have opened them */
    s.up = o.up; s.is = k; s.value = 0; s.fresh = true; s.taken = 0;
    if (e) { char m[TK_UP_TEXT]; std::snprintf(m, sizeof m, "OpenGL could not take the shared pictures (%04X).", e); gone_wrong(s, k, m); drop(s, false); return false; }
    std::fprintf(stdout, "thrillkill upscaler: %s, %dx%d to %dx%d\n", o.shared.name, k.in_w, k.in_h, k.out_w, k.out_h);
    std::lock_guard<std::mutex> l(g_mu); std::snprintf(g_state.name, sizeof g_state.name, "%s", o.shared.name);
    return true;
}
#endif
} // namespace

State state(bool ask) {
#if defined(_WIN32)
    if (ask && !g_asked.exchange(true)) asking() = Job<Nothing>([] {
        TkUpProbe p{}; const Door &d = door();
        if (d.ok) d.probe(d.dir.c_str(), &p); else { text(p.dlss_why, d.why); text(p.fsr_why, d.why); }
        std::lock_guard<std::mutex> l(g_mu);
        g_state.dlss = p.dlss != 0; g_state.fsr = p.fsr != 0; text(g_state.dlss_why, p.dlss_why); text(g_state.fsr_why, p.fsr_why); g_state.known = true;
        return Nothing{};
    });
#else
    if (ask && !g_asked.exchange(true)) { std::lock_guard<std::mutex> l(g_mu); text(g_state.dlss_why, "Only on Windows."); text(g_state.fsr_why, "Only on Windows."); g_state.known = true; }
#endif
    std::lock_guard<std::mutex> l(g_mu);
    return g_state;
}
void choose(const Choice &c) {
    std::lock_guard<std::mutex> l(g_mu);
    if (g_choice.kind != c.kind || g_choice.quality != c.quality) g_eased = 0;
    g_choice = c;
    if (g_choice.quality < 0 || g_choice.quality > TK_UP_ULTRA_PERFORMANCE) g_choice.quality = TK_UP_QUALITY;
}

void ease(int steps) { g_eased = std::max(0, steps); }
int eased() { return g_eased; }
bool unsettled() { return clock_ms() < g_more.load(std::memory_order_relaxed); }

#if defined(_WIN32)
Choice wanted(int out_w, int out_h) {
    Choice c; { std::lock_guard<std::mutex> l(g_mu); c = g_choice; }
    c.quality = std::min(c.quality + g_eased.load(), (int)TK_UP_ULTRA_PERFORMANCE);
    Side &s = side();
    if (s.bad.kind && (s.bad.kind != c.kind || s.bad.quality != c.quality || s.bad.out_w != out_w || s.bad.out_h != out_h)) { s.bad = {}; s.bad_why[0] = 0; tell(s); }
    if (s.bad.kind || out_w < 64 || out_h < 64) c.kind = 0;
    return c;
}
bool ready(void *(*proc)(const char *), const Choice &c, int in_w, int in_h, int out_w, int out_h, double now, bool wait) {
    Side &s = side();
    const Key k{c.kind, c.quality, in_w, in_h, out_w, out_h};
    if (s.up && s.is == k) return true;
    more(true);
    if (!(s.seen == k)) { s.since = s.seen.kind ? now : -1; s.seen = k; }
    if (s.next.valid()) {
        if (!wait && !s.next.ready()) return false;
        Opened o = s.next.get(); bool ok = false;
        if (!o.up) gone_wrong(s, s.next_is, o.why);
        else if (s.next_is == k) ok = take(s, o);
        else { close_handles(o.shared); if (s.last.valid()) s.last.wait(); s.last = Job<Nothing>([u = o.up] { door().close(u); return Nothing{}; }); }      /* the player went on in the meantime */
        tell(s);
        if (ok || s.bad.kind) return ok;
    }
    if (s.since >= 0 && now - s.since < .35 && !wait) return false;      /* a window that is being pulled larger */
    if (!functions(s, proc)) { gone_wrong(s, k, "The OpenGL driver cannot share pictures with Direct3D 12."); tell(s); return false; }
    drop(s, false);
    TkUpMake m{}; m.kind = k.kind; m.quality = k.quality; m.in_w = in_w; m.in_h = in_h; m.out_w = out_w; m.out_h = out_h;
    while (s.gl.GetError()) {}
    s.gl.GetUnsignedBytev(0x9599, m.luid); m.has_luid = s.gl.GetError() == 0;
    s.next_is = k;
    s.next = Job<Opened>([m, last = std::make_shared<Job<Nothing>>(std::move(s.last))] {
        if (last->valid()) last->wait();      /* one at a time */
        Opened o; const Door &d = door();
        if (d.ok) o.up = d.open(d.dir.c_str(), &m, &o.shared, o.why); else text(o.why, d.why);
        return o;
    });
    tell(s);
    return wait && ready(proc, c, in_w, in_h, out_w, out_h, now, true);
}
unsigned picture(int i) { return side().tex[i]; }
bool run(const float jitter[2], float dt, float fov_y, bool reset) {
    Side &s = side(); Gl &g = s.gl;
    if (!s.up) return false;
    static const GLenum lay[TK_UP_PICTURES] = {0x958D, 0x958D, 0x958D, 0x958D};
    TkUpFrame f{}; f.ready = ++s.value; f.done = ++s.value;
    f.jitter_x = jitter[0]; f.jitter_y = jitter[1]; f.dt_ms = std::max(1.f, std::min(100.f, dt * 1000.f)); f.fov_y = fov_y; f.reset = reset || s.fresh;
    g.SemaphoreParameterui64v(s.sem, 0x9595, &f.ready); g.SignalSemaphore(s.sem, 0, nullptr, 3, s.tex, lay); g.Flush();
    if (!door().run(s.up, &f)) { const Key k = s.is; gone_wrong(s, k, "The upscaler stopped working."); drop(s, false); tell(s); return false; }
    g.SemaphoreParameterui64v(s.sem, 0x9595, &f.done); g.WaitSemaphore(s.sem, 0, nullptr, 1, s.tex + TK_UP_OUT, lay);
    s.fresh = false;
    const int turn = turns(s.is.quality); if (s.taken < turn) more(++s.taken < turn);
    return true;
}
void idle() { Side &s = side(); s.seen = {}; more(false); if (s.up) { drop(s, false); tell(s); } else if (s.next.valid() && s.next.ready()) { Opened o = s.next.get(); if (o.up) { close_handles(o.shared); if (s.last.valid()) s.last.wait(); s.last = Job<Nothing>([u = o.up] { door().close(u); return Nothing{}; }); } tell(s); } }
void release(bool lost) {
    Side &s = side(); s.seen = {}; drop(s, lost);
    if (s.next.valid()) {
        Opened o = s.next.get();
        close_handles(o.shared);
        if (o.up) { if (s.last.valid()) s.last.wait(); door().close(o.up); }
    }
    if (s.last.valid()) s.last.wait();
    asking().wait(); s.gl_ok = 0; tell(s);
}
#else
Choice wanted(int, int) { return {}; }
bool ready(void *(*)(const char *), const Choice &, int, int, int, int, double, bool) { return false; }
unsigned picture(int) { return 0; }
bool run(const float *, float, float, bool) { return false; }
void idle() {}
void release(bool) {}
#endif
} // namespace tkup
