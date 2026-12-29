/* Which game frame a picture shows.
 *
 * The game finishes a scene, waits for the display to turn to the other page,
 * and only then sends the list. Until that moment the page still holds the
 * frame two flips earlier, and the render thread draws queued presents later
 * still. So the newest scene is never the one on screen. Every flip gets a
 * number; a present carries the number of the list its page holds
 * (psx_title_gore.h, psx_title_present_tag), and the last scenes stay
 * reachable by it. An in-between picture shows two of them.
 */
#ifndef TK_FRAME_TAG_H
#define TK_FRAME_TAG_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* emulation thread */
void     tk_frame_on_flip(void);       /* entry of the game's flip: its scene is complete        */
void     tk_frame_flip(int page);      /* the same, for the page the list is going to draw into  */
/* The pause sends lists that go over the picture already there (box and words): the page
 * keeps showing its scene. The game makes both draw areas the upper page for as long as
 * it lasts, and the lower one its copy. All lists of one pause share a number, and what
 * is kept by number is looked up under the scene's own (tk_frame_base). */
void     tk_frame_flip_over(void);
uint32_t tk_frame_base(uint32_t flip); /* any thread */
uint32_t tk_frame_over(void);          /* the number that the next such list gets or has; it is kept for it from here on */
void     tk_frame_no_scene(uint32_t flip);          /* its page shows no scene any more: what is added to one goes */
void     tk_frame_on_kick(void);       /* that list goes out: the page holds it from here on     */
uint32_t tk_frame_now(void);           /* number of the last flip, from 1. Goes back with a match    */
uint32_t tk_frame_newest(void);        /* any thread: the highest one given so far. Never goes back  */
void     tk_frame_forget(void);        /* a loaded state: no page has a known frame              */
/* With Fast Loading the loading picture would only flash up: what the game shows from its
 * request on is black, and says so by its number, so that a present drawn later knows too. */
#define  TK_FRAME_BLACK 0xFFFFFFFFu
void     tk_frame_cover(void);         /* every picture is black from here on                    */
void     tk_frame_uncover(int at_once);      /* 0: except pages that hold the list now going out or a later one */
int      tk_frame_covered(void);       /* any thread                                             */
void     tk_frame_leave(int on);       /* the scene on display is about to end: it sinks to black */
int      tk_frame_leaving(void);       /* any thread                                             */
/* A see-through letter of the scene (combo counters are added to the picture like light):
 * x0 y0 x1 y1 in parts of the whole picture, y down. Before the kick of its list. */
enum { TK_FRAME_LETTERS = 16 };
void     tk_frame_letter(float x0, float y0, float x1, float y1);
int      tk_frame_letters(uint32_t flip, float (*box)[4]);                  /* any thread; box[TK_FRAME_LETTERS] */
/* How bright the game has its arena, a factor on displayed values. A kill move turns it
 * down to about half, the result screen from there to black, and what is added to the
 * picture has to go along. */
void     tk_frame_set_light(float light);                                   /* emulation thread, after tk_frame_flip */
float    tk_frame_light(uint32_t flip, float between);                      /* render thread; between >= 0: of the in-between picture */
float    tk_frame_shown(uint32_t flip, float between);                      /* the same without the kill move: 1 until the fade to black */
/* render thread: what the in-between picture built last shows */
void     tk_frame_set_picture(uint32_t from, uint32_t to, float alpha);
int      tk_frame_picture(uint32_t *from, uint32_t *to, float *alpha);      /* 0: there is none  */
#ifdef __cplusplus
}
#include <algorithm>
#include <array>
#include <memory>
#include <mutex>
#include <vector>
namespace tktag {
constexpr uint32_t kRecent = 32;             /* the render queue holds at most 8 vblanks; ticks played again use up numbers */
/* Every ring of frames is known here: what the two pages show at a tick is kept with that
 * tick (tk_timeline.h), however many numbers are given out before a match goes back to it. */
class Ring {
public:
    Ring() { std::lock_guard<std::mutex> l(mu()); all().push_back(this); }
    virtual ~Ring() { std::lock_guard<std::mutex> l(mu()); auto &a = all(); a.erase(std::remove(a.begin(), a.end(), this), a.end()); }
    Ring(const Ring &) = delete;
    Ring &operator=(const Ring &) = delete;
    virtual std::shared_ptr<const void> keep(uint32_t flip) const = 0;             /* null: it has none of that number */
    virtual void back(uint32_t flip, const std::shared_ptr<const void> &f) = 0;
    bool scene = false;                                                            /* its frames add to a picture of the scene: nothing to do on a page without one */
    static std::vector<Ring *> &all() { static std::vector<Ring *> v; return v; }
    static std::mutex &mu() { static std::mutex m; return m; }
};
/* The last frames by number. T has `uint32_t flip`. */
template <class T> struct Recent final : Ring {
    explicit Recent(bool in_scene = false) { scene = in_scene; }
    void put(uint32_t flip, std::shared_ptr<const T> f) { std::lock_guard<std::mutex> l(own); at[flip % kRecent] = std::move(f); }      /* null: that frame shows no scene */
    std::shared_ptr<const T> get(uint32_t flip) const { return find(tk_frame_base(flip)); }
    void clear() { std::lock_guard<std::mutex> l(own); for (auto &f : at) f.reset(); }
    std::shared_ptr<const void> keep(uint32_t flip) const override { return find(flip); }
    void back(uint32_t flip, const std::shared_ptr<const void> &f) override { put(flip, std::static_pointer_cast<const T>(f)); }
private:
    mutable std::mutex own;
    std::array<std::shared_ptr<const T>, kRecent> at;
    std::shared_ptr<const T> find(uint32_t flip) const { std::lock_guard<std::mutex> l(own); const auto &f = at[flip % kRecent]; return flip && f && f->flip == flip ? f : nullptr; }
};
} // namespace tktag
#endif
#endif /* TK_FRAME_TAG_H */
