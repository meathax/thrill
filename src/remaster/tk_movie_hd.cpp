/*
 * tk_movie_hd.cpp — Thrill Kill Remaster HD FMV Replacement Layer
 *
 * Decodes local upscaled MP4s (assets/fmv/<STEM>.mp4) asynchronously via
 * Windows Media Foundation (IMFSourceReader -> RGB32 BGRX) and presents them
 * at display resolution inside psx_title_film_draw(), locked to the disc
 * sector the guest had read when it showed its own frame.
 */
#include "tk_movie_hd.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

#include "cdrom.h"
#include "mdec.h"
#include "tk_layer_files.h"
#include "tk_movie_restore.h"

extern "C" float gl_renderer_get_post_brightness(void);
extern "C" float gl_renderer_get_post_gamma(void);

#if defined(_WIN32)
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <objbase.h>
#include <propvarutil.h>
#endif

namespace tkmoviehd {
namespace {

namespace fs = std::filesystem;

using GLuint = unsigned int;
using GLint = int;
using GLenum = unsigned int;
using GLsizei = int;
using GLboolean = unsigned char;

struct GlFns {
    void (*GenTextures)(GLsizei, GLuint *) = nullptr;
    void (*DeleteTextures)(GLsizei, const GLuint *) = nullptr;
    void (*ActiveTexture)(GLenum) = nullptr;
    void (*BindTexture)(GLenum, GLuint) = nullptr;
    void (*TexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *) = nullptr;
    void (*TexSubImage2D)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *) = nullptr;
    void (*TexParameteri)(GLenum, GLenum, GLint) = nullptr;
    void (*PixelStorei)(GLenum, GLint) = nullptr;
    GLuint (*CreateShader)(GLenum) = nullptr;
    void (*ShaderSource)(GLuint, GLsizei, const char *const *, const GLint *) = nullptr;
    void (*CompileShader)(GLuint) = nullptr;
    void (*GetShaderiv)(GLuint, GLenum, GLint *) = nullptr;
    void (*DeleteShader)(GLuint) = nullptr;
    GLuint (*CreateProgram)(void) = nullptr;
    void (*AttachShader)(GLuint, GLuint) = nullptr;
    void (*LinkProgram)(GLuint) = nullptr;
    void (*GetProgramiv)(GLuint, GLenum, GLint *) = nullptr;
    void (*DeleteProgram)(GLuint) = nullptr;
    void (*UseProgram)(GLuint) = nullptr;
    GLint (*GetUniformLocation)(GLuint, const char *) = nullptr;
    void (*Uniform1i)(GLint, GLint) = nullptr;
    void (*Uniform2f)(GLint, float, float) = nullptr;
    void (*GenVertexArrays)(GLsizei, GLuint *) = nullptr;
    void (*DeleteVertexArrays)(GLsizei, const GLuint *) = nullptr;
    void (*BindVertexArray)(GLuint) = nullptr;
    void (*Viewport)(GLint, GLint, GLsizei, GLsizei) = nullptr;
    void (*Scissor)(GLint, GLint, GLsizei, GLsizei) = nullptr;
    void (*Enable)(GLenum) = nullptr;
    void (*Disable)(GLenum) = nullptr;
    void (*ClearColor)(float, float, float, float) = nullptr;
    void (*Clear)(GLenum) = nullptr;
    void (*ColorMask)(GLboolean, GLboolean, GLboolean, GLboolean) = nullptr;
    void (*DrawArrays)(GLenum, GLint, GLsizei) = nullptr;
    void (*GetIntegerv)(GLenum, GLint *) = nullptr;
    void (*GetFloatv)(GLenum, float *) = nullptr;
    GLboolean (*IsEnabled)(GLenum) = nullptr;
};

template <class Fn>
bool load_gl_fn(PsxTitleGoreProc proc, const char *name, Fn &out) {
    out = reinterpret_cast<Fn>(proc(name));
    return out != nullptr;
}

constexpr const char *kVertSrc = R"GLSL(#version 330 core
out vec2 v_uv;
void main() {
    vec2 p = vec2((gl_VertexID & 1) * 2.0 - 1.0, (gl_VertexID >> 1) * 2.0 - 1.0);
    v_uv = vec2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
    gl_Position = vec4(p, 0.0, 1.0);
}
)GLSL";

constexpr const char *kFragSrc = R"GLSL(#version 330 core
in vec2 v_uv;
uniform sampler2D u_tex;
uniform vec2 u_tone;
out vec4 o_col;
void main() {
    vec3 c = texture(u_tex, v_uv).rgb;
    c = clamp(c * u_tone.x, 0.0, 1.0);
    c = pow(c, vec3(u_tone.y));
    o_col = vec4(c, 1.0);
}
)GLSL";

std::atomic<int> g_wanted{0};

struct ActiveMovieQuery {
    TkMovieId id = TK_MOVIE_INVALID;
    const TkMovieStreamDesc *desc = nullptr;
    uint32_t frame = 0;
};

ActiveMovieQuery query_movie(int lba) {
    ActiveMovieQuery q;
    if (!g_wanted.load() || lba < 0) return q;
    const TkMovieStreamDesc *desc = tk_movie_find_by_lba_range(static_cast<uint32_t>(lba));
    if (!desc) return q;
    const uint32_t spf = desc->sectors_per_frame ? desc->sectors_per_frame : TK_MOVIE_SECTORS_PER_VIDEO_FRAME;
    q.id = desc->id;
    q.desc = desc;
    q.frame = (static_cast<uint32_t>(lba) - desc->iso_lba) / spf;
    if (desc->end_frame > 0u) q.frame = std::min(q.frame, desc->end_frame);
    return q;
}

fs::path find_movie_mp4(const char *stem) {
    if (!stem || !*stem) return {};
    const std::string rel_assets = std::string("assets/fmv/") + stem + ".mp4";
    if (const fs::path dir = tklayer::asset_dir(rel_assets.c_str()); !dir.empty()) {
        return dir / (std::string(stem) + ".mp4");
    }
    return {};
}

struct FrameBuf {
    std::vector<uint8_t> bgrx;
    int w = 0;
    int h = 0;
    uint32_t frame_idx = 0;
    uint64_t seq = 0;
    TkMovieId movie_id = TK_MOVIE_INVALID;
};

#if defined(_WIN32)
/* Asked for by name: Windows N has no Media Foundation, and must start the game all the same. */
struct MfFns {
    decltype(&::MFStartup) Startup = nullptr;
    decltype(&::MFShutdown) Shutdown = nullptr;
    decltype(&::MFCreateAttributes) CreateAttributes = nullptr;
    decltype(&::MFCreateMediaType) CreateMediaType = nullptr;
    decltype(&::MFCreateSourceReaderFromURL) CreateSourceReaderFromURL = nullptr;
    bool ok = false;
    MfFns() {
        const HMODULE plat = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        const HMODULE read = LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!plat || !read) return;
        const auto get = [](HMODULE m, const char *name, auto &fn) {
            fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(reinterpret_cast<void *>(GetProcAddress(m, name)));
            return fn != nullptr;
        };
        ok = get(plat, "MFStartup", Startup) && get(plat, "MFShutdown", Shutdown) &&
             get(plat, "MFCreateAttributes", CreateAttributes) && get(plat, "MFCreateMediaType", CreateMediaType) &&
             get(read, "MFCreateSourceReaderFromURL", CreateSourceReaderFromURL);
    }
};
const MfFns &mf() { static const MfFns fns; return fns; }

class MfDecoder {
public:
    ~MfDecoder() { close(); }

    bool open(const fs::path &path) {
        close();
        if (!mf().ok) return false;
        if (!com_init_) {
            const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            if (SUCCEEDED(hr)) { com_init_ = true; com_owns_init_ = true; }
            else if (hr == RPC_E_CHANGED_MODE) { com_init_ = true; }
        }
        if (!mf_init_) {
            if (FAILED(mf().Startup(MF_VERSION, MFSTARTUP_LITE))) return false;
            mf_init_ = true;
        }

        IMFAttributes *attrs = nullptr;
        if (FAILED(mf().CreateAttributes(&attrs, 1))) return false;
        attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);

        HRESULT hr = mf().CreateSourceReaderFromURL(path.c_str(), attrs, &reader_);
        attrs->Release();
        if (FAILED(hr) || !reader_) {
            close();
            return false;
        }

        reader_->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
        reader_->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), TRUE);

        IMFMediaType *out_type = nullptr;
        hr = mf().CreateMediaType(&out_type);
        if (SUCCEEDED(hr)) {
            out_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            out_type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
            hr = reader_->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, out_type);
            out_type->Release();
        }
        if (FAILED(hr)) {
            close();
            return false;
        }

        IMFMediaType *cur_type = nullptr;
        if (FAILED(reader_->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &cur_type)) || !cur_type) {
            close();
            return false;
        }
        UINT32 w = 0, h = 0;
        hr = MFGetAttributeSize(cur_type, MF_MT_FRAME_SIZE, &w, &h);
        UINT32 fps_num = 15, fps_den = 1;
        if (SUCCEEDED(MFGetAttributeRatio(cur_type, MF_MT_FRAME_RATE, &fps_num, &fps_den)) && fps_num > 0 && fps_den > 0) {
            fps_num_ = fps_num;
            fps_den_ = fps_den;
        }
        LONG stride = 0;
        if (FAILED(cur_type->GetUINT32(MF_MT_DEFAULT_STRIDE, reinterpret_cast<UINT32 *>(&stride)))) {
            stride = static_cast<LONG>(w * 4u);
        }
        cur_type->Release();

        if (FAILED(hr) || w == 0 || h == 0) {
            close();
            return false;
        }
        w_ = static_cast<int>(w);
        h_ = static_cast<int>(h);
        default_stride_ = stride;
        cur_frame_ = -1;
        eof_ = false;
        return true;
    }

    void close() {
        if (reader_) {
            reader_->Release();
            reader_ = nullptr;
        }
        w_ = 0;
        h_ = 0;
        default_stride_ = 0;
        cur_frame_ = -1;
        eof_ = false;
        broken_ = false;
    }

    void shutdown() {
        close();
        if (mf_init_) {
            mf().Shutdown();
            mf_init_ = false;
        }
        if (com_owns_init_) {
            CoUninitialize();
            com_owns_init_ = false;
        }
        com_init_ = false;
    }

    /* The file cannot go on: a read failed, or it ended more than a second before the film. */
    bool broken() const { return broken_; }

    bool decode_to(uint32_t target_frame, std::vector<uint8_t> &out_bgrx, int &out_w, int &out_h, uint32_t &out_idx) {
        if (!reader_ || w_ <= 0 || h_ <= 0) return false;
        const int target = static_cast<int>(target_frame);

        if (cur_frame_ == target) return false;

        if (target < cur_frame_ || (cur_frame_ >= 0 ? (target - cur_frame_ > 45) : (target > 45))) {
            PROPVARIANT pos;
            PropVariantInit(&pos);
            pos.vt = VT_I8;
            const int64_t t_100ns = (static_cast<int64_t>(target) * 10000000LL * static_cast<int64_t>(fps_den_)) /
                                    static_cast<int64_t>(fps_num_);
            pos.hVal.QuadPart = std::max<int64_t>(0, t_100ns);
            const HRESULT shr = reader_->SetCurrentPosition(GUID_NULL, pos);
            PropVariantClear(&pos);
            if (FAILED(shr)) {
                broken_ = true;
                return false;
            }
            cur_frame_ = -1;
            eof_ = false;
        }

        if (eof_) {
            broken_ = static_cast<int64_t>(target - end_frame_) * fps_den_ > static_cast<int64_t>(fps_num_);
            return false;
        }

        IMFSample *last_sample = nullptr;
        int last_idx = cur_frame_;

        while (cur_frame_ < target) {
            DWORD flags = 0;
            LONGLONG ts = 0;
            IMFSample *sample = nullptr;
            const HRESULT hr = reader_->ReadSample(
                static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),
                0, nullptr, &flags, &ts, &sample);
            if (FAILED(hr)) {
                if (last_sample) last_sample->Release();
                broken_ = true;
                return false;
            }
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
                if (sample) sample->Release();
                eof_ = true;
                end_frame_ = std::max(cur_frame_, 0);
                break;
            }
            if (!sample) continue;

            const int ts_frame = static_cast<int>(
                std::llround((static_cast<double>(ts) * static_cast<double>(fps_num_)) /
                             (10000000.0 * static_cast<double>(fps_den_))));
            cur_frame_ = (ts_frame >= 0) ? ts_frame : (cur_frame_ + 1);
            if (last_sample) last_sample->Release();
            last_sample = sample;
            last_idx = cur_frame_;
        }

        if (!last_sample) return false;
        const bool copied = copy_sample(last_sample, out_bgrx);
        last_sample->Release();
        if (!copied) return false;

        out_w = w_;
        out_h = h_;
        out_idx = static_cast<uint32_t>(std::max(0, last_idx));
        return true;
    }

private:
    bool copy_sample(IMFSample *sample, std::vector<uint8_t> &dst) {
        IMFMediaBuffer *buf = nullptr;
        if (FAILED(sample->ConvertToContiguousBuffer(&buf)) || !buf) return false;

        const size_t row_bytes = static_cast<size_t>(w_) * 4u;
        dst.resize(row_bytes * static_cast<size_t>(h_));

        IMF2DBuffer *buf2d = nullptr;
        bool ok = false;
        if (SUCCEEDED(buf->QueryInterface(__uuidof(IMF2DBuffer), reinterpret_cast<void **>(&buf2d))) && buf2d) {
            BYTE *scan0 = nullptr;
            LONG pitch = 0;
            if (SUCCEEDED(buf2d->Lock2D(&scan0, &pitch)) && scan0) {
                for (int y = 0; y < h_; ++y) {
                    const BYTE *src_row = scan0 + static_cast<ptrdiff_t>(y) * pitch;
                    std::memcpy(dst.data() + static_cast<size_t>(y) * row_bytes, src_row, row_bytes);
                }
                buf2d->Unlock2D();
                ok = true;
            }
            buf2d->Release();
        } else {
            BYTE *ptr = nullptr;
            DWORD max_len = 0, cur_len = 0;
            if (SUCCEEDED(buf->Lock(&ptr, &max_len, &cur_len)) && ptr) {
                const LONG pitch = default_stride_ ? default_stride_ : static_cast<LONG>(row_bytes);
                const size_t abs_pitch = static_cast<size_t>(std::abs(pitch));
                if (abs_pitch * static_cast<size_t>(h_) <= static_cast<size_t>(cur_len)) {
                    for (int y = 0; y < h_; ++y) {
                        const int src_y = (pitch >= 0) ? y : (h_ - 1 - y);
                        std::memcpy(dst.data() + static_cast<size_t>(y) * row_bytes,
                                    ptr + static_cast<size_t>(src_y) * abs_pitch, row_bytes);
                    }
                    ok = true;
                }
                buf->Unlock();
            }
        }
        buf->Release();
        return ok;
    }

    IMFSourceReader *reader_ = nullptr;
    bool broken_ = false;
    int end_frame_ = 0;
    int w_ = 0;
    int h_ = 0;
    LONG default_stride_ = 0;
    UINT32 fps_num_ = 15;
    UINT32 fps_den_ = 1;
    int cur_frame_ = -1;
    bool eof_ = false;
    bool com_init_ = false;
    bool com_owns_init_ = false;
    bool mf_init_ = false;
};
#endif

struct Engine {
    GlFns gl;
    bool gl_ready = false;
    bool gl_failed = false;
    GLuint prog = 0;
    GLuint vao = 0;
    GLuint tex = 0;
    GLint u_tex = -1;
    GLint u_tone = -1;
    int tex_w = 0;
    int tex_h = 0;
    uint64_t uploaded_seq = 0;
    TkMovieId uploaded_movie = TK_MOVIE_INVALID;

    std::mutex mu;
    std::condition_variable cv;
    std::thread worker;
    bool quit = false;
    TkMovieId req_movie = TK_MOVIE_INVALID;
    std::string req_stem;
    uint32_t req_frame = 0;
    uint64_t req_gen = 0;
    bool req_dirty = false;
    FrameBuf ready_frame;
    std::vector<uint8_t> upload_bgrx;
    uint64_t next_seq = 1;
    TkMovieId failed_movie = TK_MOVIE_INVALID;      /* no file, or none that this computer can read */

    TkMovieId wait_movie = TK_MOVIE_INVALID;        /* the drawing thread's: since when it waits for the first picture */
    std::chrono::steady_clock::time_point wait_since;

    void start_worker() {
        if (worker.joinable()) return;
        quit = false;
        worker = std::thread([this] { worker_loop(); });
    }

    void stop_worker() {
        {
            std::lock_guard<std::mutex> lock(mu);
            quit = true;
            req_movie = TK_MOVIE_INVALID;
            req_dirty = true;
        }
        cv.notify_all();
        if (worker.joinable()) worker.join();
    }

    void request(TkMovieId id, const char *stem, uint32_t frame) {
        std::lock_guard<std::mutex> lock(mu);
        if (id != TK_MOVIE_INVALID && !worker.joinable()) start_worker();
        if (id == TK_MOVIE_INVALID) {
            ready_frame.movie_id = TK_MOVIE_INVALID;
            if (req_movie != TK_MOVIE_INVALID) ++req_gen;
        } else if (req_movie != id) {
            ++req_gen;
            if (failed_movie == id) failed_movie = TK_MOVIE_INVALID;
        }
        if (req_movie != id || req_frame != frame) {
            req_movie = id;
            req_stem = stem ? stem : "";
            req_frame = frame;
            req_dirty = true;
            cv.notify_one();
        }
    }

    void worker_loop() {
#if defined(_WIN32)
        MfDecoder dec;
        TkMovieId open_id = TK_MOVIE_INVALID;
        uint64_t open_gen = 0;
        bool open_failed = false;
        std::vector<uint8_t> scratch;

        for (;;) {
            TkMovieId target_id = TK_MOVIE_INVALID;
            std::string target_stem;
            uint32_t target_frame = 0;
            uint64_t target_gen = 0;
            {
                std::unique_lock<std::mutex> lock(mu);
                cv.wait(lock, [this] { return quit || req_dirty; });
                if (quit) break;
                target_id = req_movie;
                target_stem = req_stem;
                target_frame = req_frame;
                target_gen = req_gen;
                req_dirty = false;
            }

            if (target_id == TK_MOVIE_INVALID) {
                dec.close();
                open_id = TK_MOVIE_INVALID;
                open_gen = target_gen;
                open_failed = false;
                continue;
            }

            if (target_id != open_id || target_gen != open_gen) {
                dec.close();
                open_id = target_id;
                open_gen = target_gen;
                open_failed = false;
                const fs::path mp4 = find_movie_mp4(target_stem.c_str());
                if (mp4.empty() || !dec.open(mp4)) {
                    open_failed = true;
                    {
                        std::lock_guard<std::mutex> lock(mu);
                        failed_movie = target_id;
                    }
                    std::fprintf(stdout, "thrillkill hd fmv: %s.mp4 not available; using native MDEC\n", target_stem.c_str());
                    std::fflush(stdout);
                    continue;
                }
                {
                    std::lock_guard<std::mutex> lock(mu);
                    if (failed_movie == target_id) failed_movie = TK_MOVIE_INVALID;
                }
                std::fprintf(stdout, "thrillkill hd fmv: playing %s\n", tklayer::utf8(mp4).c_str());
                std::fflush(stdout);
            }

            if (open_failed) continue;

            int w = 0, h = 0;
            uint32_t got_idx = 0;
            if (dec.decode_to(target_frame, scratch, w, h, got_idx)) {
                std::lock_guard<std::mutex> lock(mu);
                if (req_movie == target_id) {
                    ready_frame.bgrx.swap(scratch);
                    ready_frame.w = w;
                    ready_frame.h = h;
                    ready_frame.frame_idx = got_idx;
                    ready_frame.movie_id = target_id;
                    ready_frame.seq = next_seq++;
                }
            } else if (dec.broken()) {
                open_failed = true;
                {
                    std::lock_guard<std::mutex> lock(mu);
                    failed_movie = target_id;
                }
                std::fprintf(stdout, "thrillkill hd fmv: %s.mp4 stopped at frame %u; using native MDEC\n", target_stem.c_str(), target_frame);
                std::fflush(stdout);
            }
        }
        dec.shutdown();
#endif
    }

    bool init_gl(PsxTitleGoreProc proc) {
        if (gl_ready) return true;
        if (gl_failed || !proc) return false;

        bool ok = true;
        ok &= load_gl_fn(proc, "glGenTextures", gl.GenTextures);
        ok &= load_gl_fn(proc, "glDeleteTextures", gl.DeleteTextures);
        ok &= load_gl_fn(proc, "glActiveTexture", gl.ActiveTexture);
        ok &= load_gl_fn(proc, "glBindTexture", gl.BindTexture);
        ok &= load_gl_fn(proc, "glTexImage2D", gl.TexImage2D);
        ok &= load_gl_fn(proc, "glTexSubImage2D", gl.TexSubImage2D);
        ok &= load_gl_fn(proc, "glTexParameteri", gl.TexParameteri);
        ok &= load_gl_fn(proc, "glPixelStorei", gl.PixelStorei);
        ok &= load_gl_fn(proc, "glCreateShader", gl.CreateShader);
        ok &= load_gl_fn(proc, "glShaderSource", gl.ShaderSource);
        ok &= load_gl_fn(proc, "glCompileShader", gl.CompileShader);
        ok &= load_gl_fn(proc, "glGetShaderiv", gl.GetShaderiv);
        ok &= load_gl_fn(proc, "glDeleteShader", gl.DeleteShader);
        ok &= load_gl_fn(proc, "glCreateProgram", gl.CreateProgram);
        ok &= load_gl_fn(proc, "glAttachShader", gl.AttachShader);
        ok &= load_gl_fn(proc, "glLinkProgram", gl.LinkProgram);
        ok &= load_gl_fn(proc, "glGetProgramiv", gl.GetProgramiv);
        ok &= load_gl_fn(proc, "glDeleteProgram", gl.DeleteProgram);
        ok &= load_gl_fn(proc, "glUseProgram", gl.UseProgram);
        ok &= load_gl_fn(proc, "glGetUniformLocation", gl.GetUniformLocation);
        ok &= load_gl_fn(proc, "glUniform1i", gl.Uniform1i);
        ok &= load_gl_fn(proc, "glUniform2f", gl.Uniform2f);
        ok &= load_gl_fn(proc, "glGenVertexArrays", gl.GenVertexArrays);
        ok &= load_gl_fn(proc, "glDeleteVertexArrays", gl.DeleteVertexArrays);
        ok &= load_gl_fn(proc, "glBindVertexArray", gl.BindVertexArray);
        ok &= load_gl_fn(proc, "glViewport", gl.Viewport);
        ok &= load_gl_fn(proc, "glScissor", gl.Scissor);
        ok &= load_gl_fn(proc, "glEnable", gl.Enable);
        ok &= load_gl_fn(proc, "glDisable", gl.Disable);
        ok &= load_gl_fn(proc, "glClearColor", gl.ClearColor);
        ok &= load_gl_fn(proc, "glClear", gl.Clear);
        ok &= load_gl_fn(proc, "glColorMask", gl.ColorMask);
        ok &= load_gl_fn(proc, "glDrawArrays", gl.DrawArrays);
        ok &= load_gl_fn(proc, "glGetIntegerv", gl.GetIntegerv);
        ok &= load_gl_fn(proc, "glGetFloatv", gl.GetFloatv);
        ok &= load_gl_fn(proc, "glIsEnabled", gl.IsEnabled);
        if (!ok) {
            gl_failed = true;
            return false;
        }

        auto compile = [&](GLenum kind, const char *src) -> GLuint {
            GLuint s = gl.CreateShader(kind);
            gl.ShaderSource(s, 1, &src, nullptr);
            gl.CompileShader(s);
            GLint st = 0;
            gl.GetShaderiv(s, 0x8B81u /* GL_COMPILE_STATUS */, &st);
            if (!st) {
                gl.DeleteShader(s);
                return 0;
            }
            return s;
        };

        GLuint vs = compile(0x8B31u /* GL_VERTEX_SHADER */, kVertSrc);
        GLuint fs = compile(0x8B30u /* GL_FRAGMENT_SHADER */, kFragSrc);
        if (!vs || !fs) {
            if (vs) gl.DeleteShader(vs);
            if (fs) gl.DeleteShader(fs);
            gl_failed = true;
            return false;
        }

        prog = gl.CreateProgram();
        gl.AttachShader(prog, vs);
        gl.AttachShader(prog, fs);
        gl.LinkProgram(prog);
        gl.DeleteShader(vs);
        gl.DeleteShader(fs);

        GLint linked = 0;
        gl.GetProgramiv(prog, 0x8B82u /* GL_LINK_STATUS */, &linked);
        if (!linked) {
            gl.DeleteProgram(prog);
            prog = 0;
            gl_failed = true;
            return false;
        }

        u_tex = gl.GetUniformLocation(prog, "u_tex");
        u_tone = gl.GetUniformLocation(prog, "u_tone");
        gl.GenVertexArrays(1, &vao);
        gl.GenTextures(1, &tex);
        gl_ready = true;
        return true;
    }

    void release_gl(bool lost) {
        if (!lost && gl_ready) {
            if (tex) gl.DeleteTextures(1, &tex);
            if (vao) gl.DeleteVertexArrays(1, &vao);
            if (prog) gl.DeleteProgram(prog);
        }
        tex = 0;
        vao = 0;
        prog = 0;
        tex_w = 0;
        tex_h = 0;
        uploaded_seq = 0;
        uploaded_movie = TK_MOVIE_INVALID;
        gl_ready = false;
        gl_failed = false;
    }
};

Engine *g_eng = nullptr;
Engine &eng() {
    if (!g_eng) g_eng = new Engine();
    return *g_eng;
}

} // namespace

int film15() {
    if (!g_wanted.load() || !mdec_recently_active(10u)) return -1;
    const int lba = cdrom_get_delivered_lba();
    return query_movie(lba).id == TK_MOVIE_VIRGIN ? lba : -1;
}

void idle() {
    if (!g_eng) return;
    g_eng->request(TK_MOVIE_INVALID, nullptr, 0u);
    g_eng->uploaded_movie = g_eng->wait_movie = TK_MOVIE_INVALID;
}

void draw(const PsxTitleScreenDraw &d, int lba) {
    const ActiveMovieQuery q = query_movie(lba);
    if (q.id == TK_MOVIE_INVALID) {
        idle();
        return;
    }

    Engine &e = eng();
    e.request(q.id, q.desc->stem, q.frame);

    if (!e.init_gl(d.proc)) return;

    // Upload newest decoded frame if available for the active movie (copy out under lock, upload unlocked).
    int up_w = 0, up_h = 0;
    uint64_t up_seq = 0;
    {
        std::lock_guard<std::mutex> lock(e.mu);
        if (e.ready_frame.movie_id == q.id &&
            e.ready_frame.seq != e.uploaded_seq &&
            /* Opening the file takes a while: the native film goes on until the first picture is no old one. */
            (e.uploaded_movie == q.id || e.ready_frame.frame_idx + 1u >= q.frame) &&
            e.ready_frame.w > 0 && e.ready_frame.h > 0 &&
            !e.ready_frame.bgrx.empty()) {
            e.upload_bgrx.swap(e.ready_frame.bgrx);
            up_w = e.ready_frame.w;
            up_h = e.ready_frame.h;
            up_seq = e.ready_frame.seq;
        }
    }
    if (up_seq != 0) {
        GLint prev_align = 4, prev_rowlen = 0;
        e.gl.GetIntegerv(0x0CF5u /* GL_UNPACK_ALIGNMENT */, &prev_align);
        e.gl.GetIntegerv(0x0CF2u /* GL_UNPACK_ROW_LENGTH */, &prev_rowlen);
        e.gl.ActiveTexture(0x84C0u /* GL_TEXTURE0 */);
        e.gl.BindTexture(0x0DE1u /* GL_TEXTURE_2D */, e.tex);
        e.gl.PixelStorei(0x0CF5u /* GL_UNPACK_ALIGNMENT */, 4);
        e.gl.PixelStorei(0x0CF2u /* GL_UNPACK_ROW_LENGTH */, 0);
        if (e.tex_w != up_w || e.tex_h != up_h) {
            e.gl.TexImage2D(0x0DE1u, 0, 0x8058 /* GL_RGBA8 */,
                            up_w, up_h, 0,
                            0x80E1u /* GL_BGRA */, 0x1401u /* GL_UNSIGNED_BYTE */,
                            e.upload_bgrx.data());
            e.gl.TexParameteri(0x0DE1u, 0x2801u /* MIN_FILTER */, 0x2601 /* LINEAR */);
            e.gl.TexParameteri(0x0DE1u, 0x2800u /* MAG_FILTER */, 0x2601 /* LINEAR */);
            e.gl.TexParameteri(0x0DE1u, 0x2802u /* WRAP_S */, 0x812F /* CLAMP_TO_EDGE */);
            e.gl.TexParameteri(0x0DE1u, 0x2803u /* WRAP_T */, 0x812F /* CLAMP_TO_EDGE */);
            e.tex_w = up_w;
            e.tex_h = up_h;
        } else {
            e.gl.TexSubImage2D(0x0DE1u, 0, 0, 0, e.tex_w, e.tex_h,
                               0x80E1u /* GL_BGRA */, 0x1401u /* GL_UNSIGNED_BYTE */,
                               e.upload_bgrx.data());
        }
        e.gl.PixelStorei(0x0CF5u /* GL_UNPACK_ALIGNMENT */, prev_align);
        e.gl.PixelStorei(0x0CF2u /* GL_UNPACK_ROW_LENGTH */, prev_rowlen);
        e.gl.BindTexture(0x0DE1u, 0);
        e.uploaded_seq = up_seq;
        e.uploaded_movie = q.id;
    }

    {
        std::lock_guard<std::mutex> lock(e.mu);
        if (e.failed_movie == q.id) return;
    }
    const bool ready = e.uploaded_movie == q.id && e.tex_w > 0 && e.tex_h > 0;
    if (!ready) {
        /* Black while the file opens: the native film has another size, and the change would jump. Not for long. */
        const auto now = std::chrono::steady_clock::now();
        if (e.wait_movie != q.id) {
            e.wait_movie = q.id;
            e.wait_since = now;
        }
        if (now - e.wait_since > std::chrono::milliseconds(500)) return;
    }

    // Fit HD movie inside window rect (d.x, d.y, d.w, d.h) with exact aspect ratio & pure black matte.
    const double win_aspect = static_cast<double>(d.w) / static_cast<double>(std::max(1, d.h));
    const double vid_aspect = static_cast<double>(std::max(1, e.tex_w)) / static_cast<double>(std::max(1, e.tex_h));
    int dst_w = d.w;
    int dst_h = d.h;
    if (vid_aspect > win_aspect) {
        dst_h = std::max(1, static_cast<int>(std::llround(static_cast<double>(d.w) / vid_aspect)));
    } else {
        dst_w = std::max(1, static_cast<int>(std::llround(static_cast<double>(d.h) * vid_aspect)));
    }
    const int dst_x = d.x + (d.w - dst_w) / 2;
    const int dst_y = d.y + (d.h - dst_h) / 2;

    const GLboolean was_blend = e.gl.IsEnabled(0x0BE2u /* GL_BLEND */);
    const GLboolean was_scissor = e.gl.IsEnabled(0x0C11u /* GL_SCISSOR_TEST */);
    const GLboolean was_depth = e.gl.IsEnabled(0x0B71u /* GL_DEPTH_TEST */);
    const GLboolean was_cull = e.gl.IsEnabled(0x0B44u /* GL_CULL_FACE */);
    float was_clear[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    e.gl.GetFloatv(0x0C22u /* GL_COLOR_CLEAR_VALUE */, was_clear);
    const auto restore_state = [&]() {
        e.gl.ClearColor(was_clear[0], was_clear[1], was_clear[2], was_clear[3]);
        (was_blend ? e.gl.Enable : e.gl.Disable)(0x0BE2u);
        (was_scissor ? e.gl.Enable : e.gl.Disable)(0x0C11u);
        (was_depth ? e.gl.Enable : e.gl.Disable)(0x0B71u);
        (was_cull ? e.gl.Enable : e.gl.Disable)(0x0B44u);
    };

    d.bind_window();
    e.gl.ColorMask(1, 1, 1, 1);
    e.gl.Disable(0x0BE2u /* GL_BLEND */);
    e.gl.Disable(0x0B71u /* GL_DEPTH_TEST */);
    e.gl.Disable(0x0B44u /* GL_CULL_FACE */);
    e.gl.Enable(0x0C11u /* GL_SCISSOR_TEST */);
    e.gl.Scissor(d.x, d.y, d.w, d.h);
    e.gl.ClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    e.gl.Clear(0x4000u /* GL_COLOR_BUFFER_BIT */);
    e.gl.Disable(0x0C11u /* GL_SCISSOR_TEST */);
    if (!ready) { restore_state(); return; }

    e.gl.Viewport(dst_x, dst_y, dst_w, dst_h);
    e.gl.UseProgram(e.prog);
    e.gl.Uniform1i(e.u_tex, 0);
    e.gl.Uniform2f(e.u_tone, gl_renderer_get_post_brightness(),
                   1.0f / std::max(gl_renderer_get_post_gamma(), 0.1f));
    e.gl.ActiveTexture(0x84C0u);
    e.gl.BindTexture(0x0DE1u, e.tex);
    e.gl.BindVertexArray(e.vao);
    e.gl.DrawArrays(0x0005u /* GL_TRIANGLE_STRIP */, 0, 4);

    e.gl.BindVertexArray(0);
    e.gl.BindTexture(0x0DE1u, 0);
    e.gl.UseProgram(0);
    e.gl.Viewport(d.x, d.y, d.w, d.h);
    restore_state();
}

void release(bool lost) {
    if (!g_eng) return;
    g_eng->stop_worker();
    g_eng->release_gl(lost);
    delete g_eng;
    g_eng = nullptr;
}

} // namespace tkmoviehd

extern "C" void tk_movie_hd_set_wanted(int on) { tkmoviehd::g_wanted.store(on != 0); }
