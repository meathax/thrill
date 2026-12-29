/* Written by tools/remaster/ui_art/pack.py: x, y, w, h in assets/ui/forge.png (forge_relief.png is half that size).
 * `edge` repeats every w pixels, `chain` every h; both run on 8 pixels past their ends for the filter. */
constexpr int kForgeW = 2048, kForgeH = 2304;
#define TK_UI_PIECES(X) \
    X(hook, 824, 1840, 266, 238) \
    X(hook_small, 1272, 622, 140, 126) \
    X(bolt0, 1272, 764, 72, 72) \
    X(bolt1, 1428, 756, 72, 72) \
    X(bolt2, 1516, 756, 72, 72) \
    X(corner, 444, 1460, 322, 322) \
    X(edge, 8, 2112, 768, 90) \
    X(arrow, 1428, 622, 168, 118) \
    X(lock, 1024, 622, 132, 168) \
    X(tick, 1736, 622, 108, 96) \
    X(cross, 1736, 734, 96, 96) \
    X(eye, 1654, 1460, 256, 256) \
    X(ear, 8, 1840, 256, 256) \
    X(hand, 280, 1840, 256, 256) \
    X(heart, 552, 1840, 256, 256) \
    X(blade, 1172, 622, 84, 168) \
    X(socket, 1612, 622, 108, 108) \
    X(skull, 856, 622, 152, 180) \
    X(chain, 1860, 8, 72, 360) \
    X(drip0, 1106, 1840, 420, 224) \
    X(drip1, 1218, 1460, 420, 280) \
    X(drip2, 782, 1460, 420, 320) \
    X(drip3, 8, 1460, 420, 364) \
    X(smear0, 8, 856, 588, 588) \
    X(smear1, 612, 856, 588, 588) \
    X(smear2, 1216, 856, 588, 588) \
    X(card, 8, 8, 832, 832) \
    X(thumb, 856, 8, 988, 598)
