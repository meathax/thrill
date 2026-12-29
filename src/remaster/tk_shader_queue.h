/*
 * tk_shader_queue.h — effect shaders, built while the game goes on.
 *
 * Without the driver's shader cache (first start, new driver, new game version)
 * the programs of the lighting or of the gore take seconds. Built inside one
 * picture they hold picture and sound for as long. So they are handed over a few
 * at a time, and nobody asks how they are before the driver says it is finished:
 * asking earlier waits. A driver that cannot say is asked for one program a picture.
 */
#ifndef TK_SHADER_QUEUE_H
#define TK_SHADER_QUEUE_H

#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace tkgl {
struct ShaderQueue {
    struct Item { unsigned *id; const char *name; std::vector<std::pair<unsigned, std::string>> parts; std::vector<unsigned> made; };
    std::vector<Item> items;
    std::vector<const unsigned *> refused;
    size_t sent = 0, seen = 0;
    bool tells = false;                      /* the driver says when a program is finished */

    void add(unsigned *id, const char *name, std::vector<std::pair<unsigned, std::string>> parts) { items.push_back({id, name, std::move(parts), {}}); }

    /* Once, on the context. strings, threads: glGetStringi and glMaxShaderCompilerThreads*, null when missing. */
    template <class G, class Strings, class Threads> void ask(G &g, Strings strings, Threads threads) {
        int n = 0;
        g.GetIntegerv(0x821D, &n);
        for (int i = 0; strings && i < n && !tells; ++i) {
            const char *e = (const char *)strings(0x1F03, (unsigned)i);
            tells = e && (!std::strcmp(e, "GL_KHR_parallel_shader_compile") || !std::strcmp(e, "GL_ARB_parallel_shader_compile"));
        }
        if (tells && threads) threads(0xFFFFFFFFu);
    }

    /* Once a picture; true when all are finished. The id of a refused program is 0 then. */
    template <class G> bool step(G &g, const char *who, double budget_ms = 4) {
        const auto t0 = std::chrono::steady_clock::now();
        const auto late = [&] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() >= budget_ms; };
        while (sent < items.size()) {
            Item &m = items[sent++];
            *m.id = g.CreateProgram();
            for (const auto &q : m.parts) {
                const unsigned o = g.CreateShader(q.first);
                const char *p = q.second.c_str();
                g.ShaderSource(o, 1, &p, nullptr);
                g.CompileShader(o);
                g.AttachShader(*m.id, o);
                m.made.push_back(o);
            }
            g.LinkProgram(*m.id);
            for (const unsigned o : m.made) g.DeleteShader(o);     /* goes with its program */
            m.parts.clear();
            if (late()) return false;
        }
        while (seen < items.size()) {
            Item &m = items[seen];
            int ok = 0;
            if (tells) { g.GetProgramiv(*m.id, 0x91B1, &ok); if (!ok) return false; }
            ok = 0;
            g.GetProgramiv(*m.id, 0x8B82, &ok);
            if (!ok) {
                char log[1500] = "";
                for (const unsigned o : m.made) {
                    int built = 0;
                    g.GetShaderiv(o, 0x8B81, &built);
                    if (!built) { g.GetShaderInfoLog(o, sizeof log, nullptr, log); std::fprintf(stdout, "%s: %s rejected: %s\n", who, m.name, log); }
                }
                log[0] = 0;
                g.GetProgramInfoLog(*m.id, sizeof log, nullptr, log);
                std::fprintf(stdout, "%s: %s did not link: %s\n", who, m.name, log);
                g.DeleteProgram(*m.id);
                *m.id = 0;
                refused.push_back(m.id);
            }
            ++seen;
            if (seen < items.size() && (!tells || late())) return false;
        }
        items.clear();
        sent = seen = 0;
        return true;
    }
};
} // namespace tkgl
#endif
