/* TK_LIGHT_TAPE=dir|first picture|count, test runs only: everything a picture is lit from goes to files in dir_STAGE,
 * and work done on the light can look at the same moment again without the game. Included by
 * tk_light_render.cpp inside its namespace. */
struct Tape {
    FILE *f = nullptr; bool out = true;
    void raw(void *p, size_t n) { if (!f || !n) return; if ((out ? std::fwrite(p, 1, n, f) : std::fread(p, 1, n, f)) != n && !out) std::memset(p, 0, n); }
    template <class T> void pod(T &v) { raw(&v, sizeof v); }
    template <class T> void vec(std::vector<T> &v) { uint32_t n = (uint32_t)v.size(); pod(n); if (!out) v.resize(n); raw(v.data(), n * sizeof(T)); }
    /* mostly empty pictures: runs of zero words */
    void px(std::vector<uint32_t> &v) {
        uint32_t n = (uint32_t)v.size(); pod(n); if (!out) v.assign(n, 0);
        for (size_t i = 0; i < n;) {
            uint32_t skip = 0, keep = 0;
            if (out) { while (i + skip < n && !v[i + skip]) ++skip; while (i + skip + keep < n && (v[i + skip + keep] || (i + skip + keep + 1 < n && v[i + skip + keep + 1]))) ++keep; }
            pod(skip); pod(keep); i += skip;
            if (!skip && !keep) break;
            raw(v.data() + i, keep * 4u); i += keep;
        }
    }
};
inline void tape_mesh(Tape &t, Mesh &m) { t.pod(m.serial); t.pod(m.parts); t.pod(m.who); t.pod(m.costume); t.pod(m.up); t.vec(m.verts); t.vec(m.tris); }
struct TapePicture { uint32_t format = 0; int w = 0, h = 0, smooth = 0; std::vector<uint32_t> d; };      /* rows are padded to whole words */
struct TapeGore { bool on = false; tkgore::GoreLayers l; TapePicture p[8]; std::vector<V3> bits; std::vector<uint32_t> rgb; };
struct TapeRef { uint16_t tp, clut; int u, v, w, h; uint64_t key; };
struct TapeFrame {
    PsxTitleLightDraw d{}; Look look; float show = 1, light = 1, t = -1; int letters = 0; float box[TK_FRAME_LETTERS][4] = {};
    LightFrame a, b; uint32_t mesh[2][1 + kSlots] = {}; bool has_a = false;
    TapePicture scene, depth, mask; TapeGore gore; std::vector<TapeRef> refs; char root[512] = "";
    std::vector<tkfx::Sprite> fx[2];         /* the game's effects, older and newer; older tapes have none */
};
inline void tape_light(Tape &t, LightFrame &f, uint32_t mesh[1 + kSlots]) {
    t.pod(f.serial); t.pod(f.flip); t.pod(f.tick); t.pod(f.page); t.pod(f.stage); t.pod(f.view); t.pod(f.view_t); t.pod(f.h); t.pod(f.arena_hidden);
    for (int i = 0; i <= kSlots; ++i) t.pod(mesh[i]);
    for (Actor &a : f.actor) { t.pod(a.live); t.pod(a.hidden); t.pod(a.pose); }
}
inline void tape_picture(Tape &t, TapePicture &p) { t.pod(p.format); t.pod(p.w); t.pod(p.h); t.pod(p.smooth); t.px(p.d); }
inline void tape_frame(Tape &t, TapeFrame &f) {
    t.pod(f.d.page); t.pod(f.d.width); t.pod(f.d.w); t.pod(f.d.h); t.pod(f.d.lit); t.pod(f.d.now); t.pod(f.d.tag); t.pod(f.d.own_depth); t.pod(f.d.between);
    t.pod(f.look); t.pod(f.show); t.pod(f.light); t.pod(f.t); t.pod(f.letters); t.pod(f.box); t.pod(f.root); t.pod(f.has_a);
    tape_light(t, f.b, f.mesh[1]); if (f.has_a) tape_light(t, f.a, f.mesh[0]);
    tape_picture(t, f.scene); tape_picture(t, f.depth); tape_picture(t, f.mask);
    t.pod(f.gore.on); if (f.gore.on) { t.pod(f.gore.l); for (TapePicture &p : f.gore.p) tape_picture(t, p); t.vec(f.gore.bits); t.vec(f.gore.rgb); }
    t.vec(f.refs); for (auto &s : f.fx) t.vec(s);
}
/* How a picture of this internal format travels: external format, type, bytes per texel. */
inline bool tape_kind(uint32_t f, uint32_t &fmt, uint32_t &type, int &bytes) {
    static const struct { uint32_t f, fmt, type; int bytes; } k[] = {{0x8058, 0x1908, 0x1401, 4}, {0x8229, 0x1903, 0x1401, 1}, {0x822B, 0x8227, 0x1401, 2}, {0x822E, 0x1903, 0x1406, 4}, {0x822D, 0x1903, 0x140B, 2}, {0x822F, 0x8227, 0x140B, 4}, {0x8230, 0x8227, 0x1406, 8}, {0x881A, 0x1908, 0x140B, 8}, {0x8814, 0x1908, 0x1406, 16}, {0x1908, 0x1908, 0x1401, 4}, {0x805B, 0x1908, 0x1403, 8}, {0x8059, 0x1908, 0x8368, 4}, {0x8C3A, 0x1907, 0x8C3B, 4}, {0x8C43, 0x1908, 0x1401, 4}};
    for (const auto &q : k) if (q.f == f) { fmt = q.fmt; type = q.type; bytes = q.bytes; return true; }
    return false;
}

struct TapeRecorder {
    std::string dir; int first = 0, count = 0, done = 0; bool asked = false; std::vector<uint64_t> images; std::vector<uint32_t> meshes;
    void (GLA *level)(GLenum, GLint, GLenum, GLint *) = nullptr; void (GLA *get)(GLenum, GLint, GLenum, GLenum, void *) = nullptr; void (GLA *param)(GLenum, GLenum, GLint *) = nullptr;
    bool on() {
        if (!asked) {
            asked = true;
            if (const char *e = std::getenv("TK_LIGHT_TAPE")) { const std::string s = e; const size_t a = s.find('|'), b = s.find('|', a == std::string::npos ? a : a + 1); if (b != std::string::npos) { dir = s.substr(0, a) + "_" + std::to_string(rr().newer ? rr().newer->stage : 0); std::error_code x; std::filesystem::create_directories(dir, x); first = std::atoi(s.c_str() + a + 1); count = std::atoi(s.c_str() + b + 1); } }
        }
        return count > done;
    }
};
inline TapeRecorder &tape() { static TapeRecorder t; return t; }
inline void tape_image(const GpuHdTextureImage &im) {
    TapeRecorder &t = tape();
    if (!t.on() || !im.rgba) return;
    char name[64]; std::snprintf(name, sizeof name, "/img_%016llx.bin", (unsigned long long)im.cache_key);
    if (FILE *f = std::fopen((t.dir + name).c_str(), "wb")) { const int32_t h[4] = {(int32_t)im.width, (int32_t)im.height, (int32_t)im.source_width, (int32_t)im.source_height}; std::fwrite(h, 1, sizeof h, f); std::fwrite(im.rgba, 4, (size_t)im.width * im.height, f); std::fclose(f); }
}
inline TapePicture tape_read(Renderer &r, GLuint tex) {
    TapePicture p; TapeRecorder &t = tape();
    if (!tex) return p;
    Gl &g = r.gl; GLint f = 0, m = 0;
    g.ActiveTexture(0x84C0); g.BindTexture(TEX2D, tex);
    t.level(TEX2D, 0, 0x1000, &p.w); t.level(TEX2D, 0, 0x1001, &p.h); t.level(TEX2D, 0, 0x1003, &f); t.param(TEX2D, 0x2800, &m); p.format = (uint32_t)f; p.smooth = m == 0x2601;
    uint32_t fmt, type; int bytes;
    if (!tape_kind(p.format, fmt, type, bytes)) { std::fprintf(stdout, "thrillkill light: tape does not know format %04x\n", p.format); p = {}; return p; }
    p.d.assign(((size_t)p.w * (size_t)bytes + 3) / 4 * (size_t)p.h, 0);
    g.PixelStorei(0x0D05, 4); t.get(TEX2D, 0, fmt, type, p.d.data());
    return p;
}
inline void tape_write(Renderer &r, const PsxTitleLightDraw &d, const Look &look, float t_) {
    TapeRecorder &t = tape();
    if (!t.on() || (int)r.frame < t.first || !r.newer) return;
    if (!t.level) { t.level = (void (GLA *)(GLenum, GLint, GLenum, GLint *))d.proc("glGetTexLevelParameteriv"); t.get = (void (GLA *)(GLenum, GLint, GLenum, GLenum, void *))d.proc("glGetTexImage"); t.param = (void (GLA *)(GLenum, GLenum, GLint *))d.proc("glGetTexParameteriv"); }
    TapeFrame f; f.d = d; f.look = look; f.show = tk_frame_shown(d.tag, d.between); f.light = tk_frame_light(d.tag, d.between); f.t = t_;
    f.b = *r.newer; f.has_a = d.between >= 0 && r.older; if (f.has_a) f.a = *r.older;
    f.letters = tk_frame_letters(f.b.flip, f.box);
    const auto mesh = [&](const std::shared_ptr<const Mesh> &m) -> uint32_t {
        if (!m) return 0;
        if (std::find(t.meshes.begin(), t.meshes.end(), m->serial) == t.meshes.end()) { t.meshes.push_back(m->serial); Mesh c = *m; Tape o; o.f = std::fopen((t.dir + "/mesh_" + std::to_string(m->serial) + ".bin").c_str(), "wb"); tape_mesh(o, c); if (o.f) std::fclose(o.f); }
        return m->serial;
    };
    for (int k = f.has_a ? 0 : 1; k < 2; ++k) { const LightFrame &q = k ? f.b : f.a; f.mesh[k][0] = mesh(q.arena); for (int s = 0; s < kSlots; ++s) f.mesh[k][1 + s] = q.actor[s].live ? mesh(q.actor[s].mesh) : 0; }
    f.scene = tape_read(r, d.scene_tex); f.depth = tape_read(r, d.depth_tex); f.mask = tape_read(r, d.mask_tex);
    if (const tkgore::GoreLayers *g = tkgore::gore_layers()) { f.gore.on = true; f.gore.l = *g; const GLuint id[8] = {g->normal, g->surface, g->flesh, g->solid, g->moved, g->fluid, g->fluid_n, g->mist}; for (int i = 0; i < 8; ++i) f.gore.p[i] = tape_read(r, id[i]); f.gore.bits = r.bits; f.gore.rgb = r.bit_rgb; }
    for (const Ref &q : r.refs) if (q.image >= 0) f.refs.push_back({q.tp, q.clut, q.u, q.v, q.w, q.h, r.images[(size_t)q.image].key});
    for (int k = f.has_a ? 0 : 1; k < 2; ++k) if (const auto s = tkfx::frame((k ? f.b : f.a).flip)) f.fx[k] = s->sprites;
    GpuHdTextureDiag diag{}; gpu_hd_textures_get_diag(&diag); if (diag.root) std::snprintf(f.root, sizeof f.root, "%s", diag.root);
    char name[32]; std::snprintf(name, sizeof name, "/pic_%03d.bin", t.done++);
    Tape o; o.f = std::fopen((t.dir + name).c_str(), "wb");
    if (!o.f) { t.count = 0; return; }
    tape_frame(o, f); std::fclose(o.f);
    r.gl.BindTexture(TEX2D, 0); while (r.gl.GetError()) {}
}
