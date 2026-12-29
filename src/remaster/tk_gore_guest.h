/*
 * tk_gore_guest.h — read-only guest layout used by the Ultra Gore layer.
 *
 * Target: Thrill Kill (U) [SLUS-00752] 1998-10-13, GAME.EXE at 0x80010000
 *         (tk-us-19981013-uncensored). Every address was recovered statically
 *         from GAME.EXE and is checked at run time against the first four
 *         instruction words of its function before any hook acts on it.
 *
 * Nothing in this header writes guest memory.
 */
#ifndef TK_GORE_GUEST_H
#define TK_GORE_GUEST_H

#include <stdint.h>

/* --- hook sites ---------------------------------------------------------- */
#define TKG_FN_CONTACT        0x80018270u /* (attacker, limb, victim, region)      */
#define TKG_FN_COMMIT_DAMAGE  0x80015E34u /* (attacker, damage, victim)            */
#define TKG_FN_REACTION       0x80017138u /* (attacker, victim, reaction)          */
#define TKG_FN_GUARD          0x80017888u /* (attacker, victim, ...) grab / block  */
#define TKG_FN_ROUND_RESET    0x8001DD7Cu
#define TKG_RA_NEXT_ROUND     0x80022914u /* its caller in the match loop: somebody was killed, those left fight on. A new match calls from 0x8001E77C */
#define TKG_FN_FINISHER_END   0x8001DAE8u
#define TKG_FN_MATCH_LOOP     0x80021A10u
#define TKG_FN_DRAW_SPRITE    0x8006E648u /* ($a0 = sprite record)                 */
#define TKG_FN_STOCK_DROP     0x8004A308u /* (x,y,z,vx,vy,vz,rx,ry,rz)             */
#define TKG_FN_STOCK_POOL_ROT 0x8004C594u /* (x,y,z,rotY)                          */
#define TKG_FN_STOCK_POOL     0x8004C6E0u /* (x,y,z)                               */
#define TKG_FN_BURST          0x80034C44u /* (x,y,z,angle) nine drops, BLOOD gated  */
#define TKG_FN_FINISHER_TICK  0x80058548u
#define TKG_FN_FINISHER_START 0x80058D24u
#define TKG_FN_FINISHER_SETUP 0x800593B4u /* overlay loaded, about to run for the first time */
#define TKG_FN_FRAME_BEGIN    0x80069608u
#define TKG_FN_FLIP           0x80069A90u
#define TKG_FN_MESH_MASTER    0x800787C4u /* (model index), matrices are ready     */

/* --- globals ------------------------------------------------------------- */
#define TKG_COMBAT_TICK       0x8009F9B8u
#define TKG_VSYNC_COUNT       0x8009F54Cu
#define TKG_GAME_MODE         0x800BE6F8u /* 0 Arcade 1 VS 2 Team 3 Practice 4 Demo */
#define TKG_STAGE             0x8009F76Cu /* the arena that is loaded; the front end's own at 0x800BE720 stays behind from the second Arcade match on */
#define TKG_BLOOD_GATE        0x800BE7ACu /* s16: guest BLOOD option               */
#define TKG_DB_INDEX          0x8009F550u
#define TKG_PAUSED            0x8009F714u /* 1: the pages do not turn, lists go over the standing picture */
#define TKG_PROJ_H            0x8009F358u
#define TKG_SET_HIDDEN        0x800E2DF0u /* u8 per part of the set: not drawn, it stands between the camera and the fight */
#define TKG_CAMERA_VIEW       0x800BE6C8u /* MATRIX: s16 m[3][3], s32 t[3]; row 0 carries the 1.6 pixel aspect */
#define TKG_LIMB_WORLD        0x800BDB38u /* MATRIX[] for the model being drawn     */
#define TKG_MODELS            0x800A6ED8u
#define TKG_MODEL_STRIDE      0x2BCu
#define TKG_COORD_SUPER       0x48u        /* GsCOORDINATE2: matrix +4, parent +0x48 */
#define TKG_MOVE_TABLE        0x800BE868u
#define TKG_CONTACT_POINT     0x800DB1E0u /* s16 x,y,z last resolved limb point     */
#define TKG_BONE_INDEX        0x800E3718u /* int [player*20 + limb]                 */
#define TKG_LIMB_POS          0x800CF5F0u /* int xyz_, stride 0x10, player 0xF0     */
#define TKG_SPRITE_BASE       0x800E38A8u
#define TKG_SPRITE_STRIDE     0x34u
#define TKG_DROP_FIRST        0x8009F1A4u
#define TKG_DROP_COUNT        40u
#define TKG_POOL_FIRST        0x8009F1BCu
#define TKG_POOL_COUNT        28u
#define TKG_PICTURES          0x800C0178u /* of sprites: x, y, words, rows in VRAM at +10h */
#define TKG_PICTURE_STRIDE    0x40u
#define TKG_PICTURE_COUNT     0x78u
#define TKG_PICTURE_FIRST     0x8009F344u /* s32: a sprite record's +2 minus this is its picture */
#define TKG_FIN_ACTIVE        0x8009F5F0u
#define TKG_FIN_KILLER        0x8009F634u
#define TKG_FIN_VICTIM        0x8009F640u
#define TKG_FIN_TICK          0x8009F778u
#define TKG_FIN_MOVE          0x8009F8C4u
/* While more than two are left, a kill is one of four short ones of the main program instead, whoever does it. FIN_TICK is its clock. */
#define TKG_FIN_BRIEF         0x8009F698u /* not 0: a short one                       */
#define TKG_FIN_BRIEF_KIND    0x8009FA2Cu /* 0..3, by the button held                 */
#define TKG_FIN_KILLS         0x8009F970u /* byte: the kill itself runs; ACTIVE alone: he may do it */
#define TKG_FIN_OVER          0x8009F21Eu /* byte: the moment he earned the last kill is over        */
#define TKG_FIN_SHORT_LEFT    0x8009F94Cu /* s32: earned a short one, ticks of that moment still to go, from 150 */
#define TKG_FIN_BEGUN         0x8009F754u /* byte: it runs, and its clock with it     */

/* --- per-fighter state (0x800DB658 + player * 0x278) --------------------- */
#define TKG_FIGHTER_BASE      0x800DB658u
#define TKG_FIGHTER_STRIDE    0x278u
#define TKG_F_MODEL           0x02u
#define TKG_F_HIDDEN          0x04u /* u8; the byte after it is another flag */
#define TKG_F_MIRRORED        0x06u
#define TKG_F_POS             0x08u /* s16 x,y,z */
#define TKG_F_YAW             0x10u
#define TKG_F_VEL             0x20u /* s16 x,y,z */
#define TKG_F_ANIM_FRAME      0x30u
#define TKG_F_MOVE            0x34u
#define TKG_F_LIMB_MASK       0x90u
#define TKG_F_CHAR            0x15Cu
#define TKG_F_COSTUME         0x15Eu
#define TKG_F_HIT_MASK        0x150u
#define TKG_F_STATE           0x172u
#define TKG_F_GRABBED_BY      0x17Cu /* s16 pair */
#define TKG_F_HITSTOP         0x1A2u
#define TKG_F_WEAPON_MOVE     0x240u

#define TKG_PLAYERS           4u
#define TKG_LIMBS             15u /* 0 pelvis, 1-3 and 4-6 legs, 7 chest, 8-10 and 11-13 arms, 14 head */

#define TKG_LIMB_PROJECTILE   0x11u
#define TKG_LIMB_SPECIAL      0x10u

#endif /* TK_GORE_GUEST_H */
