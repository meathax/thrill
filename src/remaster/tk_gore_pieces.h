/*
 * tk_gore_pieces.h — which pieces there are and what each is made of. No more
 * than that: the kill files and the deterministic part need their names only,
 * their shapes and pictures are read by tk_gore_props.h.
 */
#ifndef TK_GORE_PIECES_H
#define TK_GORE_PIECES_H

#include <cstdint>

namespace tkgore {

/* What a piece is made of: how it bounces, sticks and bleeds. */
enum class Meat : uint8_t { Muscle, Organ, Bone, Skin, Brain, Tooth, Eye, Stump, Gut, Sinew, Count };

enum class Prop : uint8_t {
#define X(name, kind, x, y, z) name,
#include "tk_gore_props.inc"
#undef X
    Count
};
constexpr int kProps = (int)Prop::Count;

} // namespace tkgore
#endif /* TK_GORE_PIECES_H */
