/* What our layers keep beside the console, by tick.
 *
 * A match goes back in time when a guessed button was wrong: the console is put back to an
 * earlier tick and plays the ticks after it again (psx_title_rollback.h). A layer that builds
 * a picture over several ticks, or counts on, has to stand where it stood at that tick. So it
 * registers a small copy function here; the last ticks are kept, and put back together.
 *
 * Not for what is computed anew with every list, for caches that go by content, nor for blood,
 * which only runs forward. Numbers that name something for the renderer (frames, meshes) never
 * go back: they are only handed out.
 *
 * Emulation thread. A layer locks its own data.
 */
#ifndef TK_TIMELINE_H
#define TK_TIMELINE_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* For C: `size` plain bytes at `at`, a static. `back` (may be null) runs after a set of them is put
 * back; `cut` (may be null) when there is nothing to put back. */
void tk_timeline_add_bytes(const char *name, void *at, size_t size);
void tk_timeline_add_calls(const char *name, void (*back)(void), void (*cut)(void));
void tk_timeline_forget(void);              /* another session: its ticks count from 0 again */
void tk_timeline_cut(void);                 /* the same, and every layer starts anew: a state from somewhere else was loaded */
/* What the engine tells (psx_title_rollback.h). */
void tk_timeline_saved(uint32_t tick);
void tk_timeline_dropped_after(uint32_t tick);
void tk_timeline_loaded(uint32_t tick);
typedef struct TkTimelineStatus { uint32_t saved, dropped, loaded, cuts, states, newest, went_back_most; int layers, held; } TkTimelineStatus;
void tk_timeline_status(TkTimelineStatus *out);
void tk_timeline_log_tick(void);            /* tk_timeline_log.cpp: once a tick, for a comparison of two runs */
#ifdef __cplusplus
}
#include <memory>
#include <vector>
namespace tktime {
constexpr uint32_t kTicks = 64;             /* the engine keeps at most 40 */
using Kept = std::shared_ptr<const void>;
struct Layer { const char *name; Kept (*keep)(); void (*back)(const void *); void (*cut)(); };
inline std::vector<Layer> &layers() { static std::vector<Layer> v; return v; }
/* template <keep, back>: T keep(); void back(const T &); a static object of this registers them. */
template <auto keep, auto back> struct Add {
    using T = decltype(keep());
    explicit Add(const char *name, void (*cut)() = nullptr) {
        layers().push_back({name, []() -> Kept { return std::make_shared<const T>(keep()); }, [](const void *p) { back(*static_cast<const T *>(p)); }, cut});
    }
};
} // namespace tktime
#endif
#endif /* TK_TIMELINE_H */
