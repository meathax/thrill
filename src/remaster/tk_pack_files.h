/* Pictures of the player's own high-resolution pack, asked for by what they show: the layers drawn at
 * window resolution (HUD, front end, results) use them without going through guest memory. */
#ifndef TK_PACK_FILES_H
#define TK_PACK_FILES_H
#include <cstdint>
#include <string>
namespace tkpack {
constexpr int kFaces = 44;                      /* costume * 11 + fighter */
enum Word {
    kWordBegin, kWordDemo, kWordWin, kWordRound, kWordContinue,
    kWordGameOver, kWordRematch, kWordYes, kWordNo, kWordCount
};
/* UTF-8; "" when there is no pack or it lacks the picture. The answer is remembered until the pack changes. */
std::string file(uint32_t upload, uint32_t palette);
std::string face(int face);
std::string arena(int stage);                   /* the small one of Arena Selection, 4 .. 6 and 8 .. 14 */
std::string logo();                             /* "Contagion" on the audio page */
std::string word(Word w);                       /* sharp chrome announcer words (SPRITES.DTA) */
std::string digit(int d);                       /* sharp chrome digits 0..9 (SPRITES.DTA) */
std::string mode_word(int mode);                /* sharp chrome mode emblems: Arcade, Versus, Team, Practice */
}
#endif
