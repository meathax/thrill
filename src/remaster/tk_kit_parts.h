/* The furniture every screen shares, so that a row, a slider or a button hint looks and moves the
 * same in the front end, in the pause menu and in PC SETTINGS. Units and rules: tk_kit.h.
 */
#ifndef TK_KIT_PARTS_H
#define TK_KIT_PARTS_H
#include <initializer_list>
#include <string>

#include "tk_kit.h"
#include "tk_layer_files.h"

namespace tkkit {
/* The lettering. Nothing on a screen is set smaller than 26 units (13 pixels at 1080 lines). */
Type title_type(float cap = 92);
Type entry_type(float on, float cap = 62);             /* a row of a menu; on: 0 resting .. 1 chosen */
Type label_type(float on, float cap = 44);             /* what a value belongs to */
Type value_type(float on, float cap = 44);
Type hint_type(float cap = 34);
Type note_type(float cap = 34);
Type off_type(Type t, float on = 0);                             /* cannot be chosen now */

/* An iron sign on two chains, the screen's name on it. (cx, cy) its middle; drop: units it still has to fall. */
void sign(Kit &k, float cx, float cy, std::string_view name, float drop = 0, float sweep = -1, float cap = 92);

/* Follows the chosen row from place to place. to(): once a frame, before drawing. */
struct Pointer {
    Box at; float seen = 0, lag = 0; bool set = false;
    void to(const Box &b, float dt, bool visible = true); void jump(const Box &b);
};
/* The plate under the chosen row, straight out of the fire, with the hook that pulls it. press: 1 right after it was confirmed .. 0. */
void chosen(Kit &k, const Pointer &p, float press = 0, bool hook = true, float alpha = 1);

/* Smoked glass in an iron frame. */
void panel(Kit &k, const Box &b, float alpha = 1, bool corners = true, float keep = .16f);
void rule(Kit &k, float cx, float y, float w, float alpha = 1);        /* a thin line that runs out at both ends */

/* value 0..1; the blood in the tube is the setting. steps > 1: notches */
void slider(Kit &k, const Box &b, float value, float on, float seed = 0, bool enabled = true);
void toggle(Kit &k, float right, float cy, float slide /*0 off .. 1 on*/, float on, bool enabled = true, float high = 60);
/* "< value >" ending at `right`, at most `room` wide. push: -1..1, the arrow just pressed. */
void chooser(Kit &k, float right, float cy, float room, std::string_view value, float on, bool can_left = true, bool can_right = true, float push = 0, bool enabled = true, float cap = 44);
void scroll(Kit &k, const Box &b, float from, float part, float alpha = 1);

/* A small iron label: whose card this is, what is active. */
float tag(Kit &k, float cx, float cy, std::string_view text, float cap = 34, float heat = 0, float alpha = 1, float room = 0);

/* Buttons and what they do, side by side. cell/label: tk_prompt_layer.h */
struct Hint { int cell = -1; std::string label, what; int cell2 = -1; bool blinks = false; };
float hints_width(const std::vector<Hint> &h, float size = 76);
/* side kMiddle: x is the middle; the strip lies in its own shade */
void hints(Kit &k, float x, float cy, const std::vector<Hint> &h, float size = 76, Side side = kMiddle, float alpha = 1, float shade = 1);

/* Pictures from disk (portraits, arenas), read in the background and kept until `keep` others were wanted since. */
class Shelf {
public:
    struct Pic { unsigned tex = 0; int w = 0, h = 0; double since = 0; };   /* tex 0: not there (yet) */
    explicit Shelf(size_t keep = 24) : keep_(keep) {}
    /* UTF-8; between begin() and end(). on_black: painted on black, which is to be see-through */
    const Pic &get(Kit &k, const std::string &path, bool on_black = false);
    void release(Kit &k, bool lost);
private:
    struct Entry { std::string path; Pic pic; int state = 0; uint64_t used = 0; bool on_black = false; };
    std::vector<Entry> e_; tklayer::Files files_; size_t keep_; uint64_t turn_ = 0;
};
} // namespace tkkit
#endif
