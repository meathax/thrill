/*
 * tk_actor_damage.cpp — Thrill Kill Remaster (M9.2 / M9.3)
 *                       Character Auxiliary Damage UV Charts, Bone-Local Wound
 *                       Anchors, Posed Gravity Drip Advection & Finisher Cut-Caps
 */

#include "tk_actor_damage.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 2.0f * kPi;
constexpr float kWetDryTauSec = 5.5f;
constexpr float kPigmentFadeTauSec = 600.0f;
constexpr float kAgeFullSec = 30.0f;
constexpr float kDripSpeedChartPerSec = 0.55f;
constexpr float kMaxSubStepSec = 1.0f / 60.0f;
constexpr float kMinDryFlushSec = 0.05f;

/* =========================================================================
 * Authoritative Oct-1998 Fighter Roster (exact g_kill_overlay_fids[0..10])
 * ========================================================================= */

const TkAdmgFighterSpec kFighterSpecs[TK_ADMG_FIGHTER_COUNT] = {
    {
        TK_ADMG_CHAR_TORMENTOR, "Tormentor", "KTOR", "TORTURE",
        "PSXDATA/KILLS/TORTURE/KTOR.BIN", 0x024, 557u, 18136u,
        TK_ADMG_OVERLAY_BASE_VA, TK_ADMG_OVERLAY_BASE_VA + 18136u,
        0x00000004u, 0x800EEC94u,
        "f371abb77835520b2771a4d0ce068199c0c5162cce4e289dd8a1425cea8b0491",
        {1.08f, 1.06f, 1.08f}
    },
    {
        TK_ADMG_CHAR_ODDBALL, "Oddball", "KJES", "JESTER",
        "PSXDATA/KILLS/JESTER/KJES.BIN", 0x03E, 774u, 11952u,
        TK_ADMG_OVERLAY_BASE_VA, TK_ADMG_OVERLAY_BASE_VA + 11952u,
        0x00000005u, 0x800EEC94u,
        "21e75b0e0a5df4645a3e6b07252b65da5d06afcbcf79f88b07e541a1e4f14abc",
        {0.96f, 1.00f, 0.96f}
    },
    {
        TK_ADMG_CHAR_DR_FAUSTUS, "Dr. Faustus", "KDOC", "DOCTOR",
        "PSXDATA/KILLS/DOCTOR/KDOC.BIN", 0x04D, 925u, 17452u,
        TK_ADMG_OVERLAY_BASE_VA, TK_ADMG_OVERLAY_BASE_VA + 17452u,
        0x00000007u, 0x800EECC0u,
        "972ab222b4d36660c1ce10a1705c63a9def4e57f52cf778192eb707d3f28d922",
        {1.00f, 1.02f, 1.00f}
    },
    {
        TK_ADMG_CHAR_BELLADONNA, "Belladonna", "KDOM", "DOMINA",
        "PSXDATA/KILLS/DOMINA/KDOM.BIN", 0x05E, 1234u, 14520u,
        TK_ADMG_OVERLAY_BASE_VA, TK_ADMG_OVERLAY_BASE_VA + 14520u,
        0x00000006u, 0x800EED10u,
        "931738740dceb2630ea8d3cb3f9a6615a2276c98ecafbfcb6b6c65b7caf92ccb",
        {0.92f, 0.98f, 0.92f}
    },
    {
        TK_ADMG_CHAR_MARUKKA, "Marukka", "KDMN", "DEMON",
        "PSXDATA/KILLS/DEMON/KDMN.BIN", 0x08C, 1859u, 11948u,
        TK_ADMG_OVERLAY_BASE_VA, TK_ADMG_OVERLAY_BASE_VA + 11948u,
        0x0000000Cu, 0x800EEC94u,
        "63d6fca2b65e6e9abfae70c1ad004700b07da5dda4c607c6c725982ebae463b8",
        {1.14f, 1.15f, 1.12f}
    },
    {
        TK_ADMG_CHAR_THE_IMP, "The Imp", "KIMP", "IMP",
        "PSXDATA/KILLS/IMP/KIMP.BIN", 0x0BA, 2376u, 8844u,
        TK_ADMG_OVERLAY_BASE_VA, TK_ADMG_OVERLAY_BASE_VA + 8844u,
        0x00000009u, 0x800EEC94u,
        "6e4536b1a6dd402311d42a765ac296212887e9c1c638b5b8d1e427ce48b78895",
        {0.84f, 1.04f, 0.84f}
    },
    {
        TK_ADMG_CHAR_CLETUS, "Cletus", "KCAN", "CANIBAL",
        "PSXDATA/KILLS/CANIBAL/KCAN.BIN", 0x070, 1478u, 9780u,
        TK_ADMG_OVERLAY_BASE_VA, TK_ADMG_OVERLAY_BASE_VA + 9780u,
        0x0000000Bu, 0x800EEC94u,
        "bfaa0f3f4de88137b6f57402a87311685ccef02bb2d83862a839c599ab04be11",
        {1.04f, 1.02f, 1.04f}
    },
    {
        TK_ADMG_CHAR_JUDAS, "Judas", "KHAF", "HAFFHAFF",
        "PSXDATA/KILLS/HAFFHAFF/KHAF.BIN", 0x0AC, 2244u, 16752u,
        TK_ADMG_OVERLAY_BASE_VA, TK_ADMG_OVERLAY_BASE_VA + 16752u,
        0x0000000Du, 0x800EEC94u,
        "9bb2cc5e9ef98eb84abc334b8f775bba5445fcc60b587e9584edb92338a455a5",
        {1.18f, 0.98f, 1.06f}
    },
    {
        TK_ADMG_CHAR_VIOLET, "Violet", "KCNT", "CONTORT",
        "PSXDATA/KILLS/CONTORT/KCNT.BIN", 0x07F, 1696u, 6860u,
        TK_ADMG_OVERLAY_BASE_VA, TK_ADMG_OVERLAY_BASE_VA + 6860u,
        0x0000000Au, 0x800EEC94u,
        "33d951de68260302bcad5f064d0a1925326fb49a242ff5bb81a13720be4ae5e3",
        {0.90f, 0.96f, 0.90f}
    },
    {
        TK_ADMG_CHAR_MAMMOTH, "Mammoth", "KAPE", "APE",
        "PSXDATA/KILLS/APE/KAPE.BIN", 0x06D, 1435u, 22576u,
        TK_ADMG_OVERLAY_BASE_VA, TK_ADMG_OVERLAY_BASE_VA + 22576u,
        0x00000008u, 0x800EEC94u,
        "c6037f9a55abfb49f4b69c8472aa17f46b7827f6d70c9c46806a747ac0b1b4fc",
        {1.26f, 1.18f, 1.22f}
    },
    {
        TK_ADMG_CHAR_CAIN, "Cain", "KFIR", "FIRE",
        "PSXDATA/KILLS/FIRE/KFIR.BIN", 0x09B, 2059u, 18160u,
        TK_ADMG_OVERLAY_BASE_VA, TK_ADMG_OVERLAY_BASE_VA + 18160u,
        0x0000000Eu, 0x800EEE10u,
        "7c714def40e62165a67e6da4ba1ca1909e8997486a695b04ae48d273b01efc42",
        {1.02f, 1.02f, 1.02f}
    }
};

struct FighterGridLayout {
    uint32_t row_heights[4];    /* sums to 960 px */
    uint32_t col_widths[4][4];  /* each row sums to 1024 px */
};

/* Matches profiles/tk-us-19981013-uncensored/remaster/actor_damage_charts.json 1:1. */
const FighterGridLayout kFighterLayouts[TK_ADMG_FIGHTER_COUNT] = {
    /* 0 Tormentor */
    {{264u, 232u, 232u, 232u}, {{240u, 288u, 272u, 224u}, {272u, 256u, 224u, 272u}, {256u, 224u, 272u, 272u}, {240u, 272u, 272u, 240u}}},
    /* 1 Oddball */
    {{264u, 232u, 232u, 232u}, {{240u, 288u, 272u, 224u}, {264u, 272u, 224u, 264u}, {272u, 224u, 264u, 264u}, {240u, 272u, 272u, 240u}}},
    /* 2 Dr. Faustus */
    {{264u, 232u, 232u, 232u}, {{240u, 288u, 272u, 224u}, {272u, 256u, 224u, 272u}, {256u, 224u, 272u, 272u}, {240u, 272u, 272u, 240u}}},
    /* 3 Belladonna */
    {{264u, 232u, 232u, 232u}, {{240u, 288u, 272u, 224u}, {272u, 256u, 224u, 272u}, {256u, 224u, 272u, 272u}, {240u, 272u, 272u, 240u}}},
    /* 4 Marukka */
    {{280u, 232u, 232u, 216u}, {{232u, 296u, 280u, 216u}, {272u, 256u, 224u, 272u}, {256u, 224u, 272u, 272u}, {240u, 272u, 272u, 240u}}},
    /* 5 The Imp */
    {{216u, 216u, 256u, 272u}, {{248u, 272u, 264u, 240u}, {272u, 256u, 224u, 272u}, {240u, 208u, 272u, 304u}, {248u, 264u, 264u, 248u}}},
    /* 6 Cletus */
    {{264u, 232u, 232u, 232u}, {{240u, 288u, 272u, 224u}, {272u, 256u, 224u, 272u}, {256u, 224u, 272u, 272u}, {240u, 272u, 272u, 240u}}},
    /* 7 Judas */
    {{296u, 224u, 224u, 216u}, {{280u, 280u, 264u, 200u}, {272u, 256u, 224u, 272u}, {256u, 224u, 272u, 272u}, {240u, 272u, 272u, 240u}}},
    /* 8 Violet */
    {{240u, 240u, 240u, 240u}, {{248u, 264u, 264u, 248u}, {272u, 256u, 224u, 272u}, {256u, 224u, 272u, 272u}, {240u, 272u, 272u, 240u}}},
    /* 9 Mammoth */
    {{288u, 248u, 224u, 200u}, {{224u, 304u, 288u, 208u}, {272u, 248u, 232u, 272u}, {248u, 232u, 280u, 264u}, {240u, 280u, 264u, 240u}}},
    /* 10 Cain */
    {{264u, 232u, 232u, 232u}, {{240u, 288u, 272u, 224u}, {272u, 256u, 224u, 272u}, {256u, 224u, 272u, 272u}, {240u, 272u, 272u, 240u}}}
};

const TkAdmgDripEdge kDripEdges[TK_ADMG_DRIP_EDGE_COUNT] = {
    {0u,  TK_ADMG_EDGE_BOTTOM, 1u,  TK_ADMG_EDGE_TOP,    false, 0.92f, "neck_front"},
    {1u,  TK_ADMG_EDGE_TOP,    0u,  TK_ADMG_EDGE_BOTTOM, false, 0.92f, "neck_front_rev"},
    {0u,  TK_ADMG_EDGE_TOP,    2u,  TK_ADMG_EDGE_TOP,    true,  0.85f, "neck_back"},
    {2u,  TK_ADMG_EDGE_TOP,    0u,  TK_ADMG_EDGE_TOP,    true,  0.85f, "neck_back_rev"},
    {1u,  TK_ADMG_EDGE_LEFT,   4u,  TK_ADMG_EDGE_TOP,    false, 0.90f, "l_shoulder_front"},
    {4u,  TK_ADMG_EDGE_TOP,    1u,  TK_ADMG_EDGE_LEFT,   false, 0.90f, "l_shoulder_rev"},
    {1u,  TK_ADMG_EDGE_RIGHT,  7u,  TK_ADMG_EDGE_TOP,    false, 0.90f, "r_shoulder_front"},
    {7u,  TK_ADMG_EDGE_TOP,    1u,  TK_ADMG_EDGE_RIGHT,  false, 0.90f, "r_shoulder_rev"},
    {2u,  TK_ADMG_EDGE_LEFT,   1u,  TK_ADMG_EDGE_RIGHT,  false, 0.88f, "torso_wrap_r"},
    {2u,  TK_ADMG_EDGE_RIGHT,  1u,  TK_ADMG_EDGE_LEFT,   false, 0.88f, "torso_wrap_l"},
    {4u,  TK_ADMG_EDGE_BOTTOM, 5u,  TK_ADMG_EDGE_TOP,    false, 0.95f, "l_elbow"},
    {5u,  TK_ADMG_EDGE_TOP,    4u,  TK_ADMG_EDGE_BOTTOM, false, 0.95f, "l_elbow_rev"},
    {5u,  TK_ADMG_EDGE_BOTTOM, 6u,  TK_ADMG_EDGE_TOP,    false, 0.92f, "l_wrist"},
    {6u,  TK_ADMG_EDGE_TOP,    5u,  TK_ADMG_EDGE_BOTTOM, false, 0.92f, "l_wrist_rev"},
    {7u,  TK_ADMG_EDGE_BOTTOM, 8u,  TK_ADMG_EDGE_TOP,    false, 0.95f, "r_elbow"},
    {8u,  TK_ADMG_EDGE_TOP,    7u,  TK_ADMG_EDGE_BOTTOM, false, 0.95f, "r_elbow_rev"},
    {8u,  TK_ADMG_EDGE_BOTTOM, 9u,  TK_ADMG_EDGE_TOP,    false, 0.92f, "r_wrist"},
    {9u,  TK_ADMG_EDGE_TOP,    8u,  TK_ADMG_EDGE_BOTTOM, false, 0.92f, "r_wrist_rev"},
    {1u,  TK_ADMG_EDGE_BOTTOM, 3u,  TK_ADMG_EDGE_TOP,    false, 0.94f, "waist_front"},
    {3u,  TK_ADMG_EDGE_TOP,    1u,  TK_ADMG_EDGE_BOTTOM, false, 0.94f, "waist_front_rev"},
    {2u,  TK_ADMG_EDGE_BOTTOM, 3u,  TK_ADMG_EDGE_TOP,    true,  0.92f, "waist_back"},
    {3u,  TK_ADMG_EDGE_LEFT,   10u, TK_ADMG_EDGE_TOP,    false, 0.92f, "l_hip"},
    {10u, TK_ADMG_EDGE_TOP,    3u,  TK_ADMG_EDGE_LEFT,   false, 0.92f, "l_hip_rev"},
    {3u,  TK_ADMG_EDGE_RIGHT,  13u, TK_ADMG_EDGE_TOP,    false, 0.92f, "r_hip"},
    {13u, TK_ADMG_EDGE_TOP,    3u,  TK_ADMG_EDGE_RIGHT,  false, 0.92f, "r_hip_rev"},
    {3u,  TK_ADMG_EDGE_BOTTOM, 10u, TK_ADMG_EDGE_TOP,    false, 0.88f, "pelvis_to_l_thigh"},
    {10u, TK_ADMG_EDGE_BOTTOM, 11u, TK_ADMG_EDGE_TOP,    false, 0.95f, "l_knee"},
    {11u, TK_ADMG_EDGE_TOP,    10u, TK_ADMG_EDGE_BOTTOM, false, 0.95f, "l_knee_rev"},
    {11u, TK_ADMG_EDGE_BOTTOM, 12u, TK_ADMG_EDGE_TOP,    false, 0.92f, "l_ankle"},
    {12u, TK_ADMG_EDGE_TOP,    11u, TK_ADMG_EDGE_BOTTOM, false, 0.92f, "l_ankle_rev"},
    {13u, TK_ADMG_EDGE_BOTTOM, 14u, TK_ADMG_EDGE_TOP,    false, 0.95f, "r_knee"},
    {14u, TK_ADMG_EDGE_TOP,    13u, TK_ADMG_EDGE_BOTTOM, false, 0.95f, "r_knee_rev"},
    {14u, TK_ADMG_EDGE_BOTTOM, 15u, TK_ADMG_EDGE_TOP,    false, 0.92f, "r_ankle"},
    {15u, TK_ADMG_EDGE_TOP,    14u, TK_ADMG_EDGE_BOTTOM, false, 0.92f, "r_ankle_rev"}
};

struct CutCapTemplate {
    uint32_t    cap_id;
    const char *name;
    uint32_t    stump_part_id;
    uint32_t    detached_root_part_id;
    uint32_t    detached_part_mask;
    float       rest_center[3];
    float       stump_normal[3];
    float       tangent[3];
    float       radius_a;
    float       radius_b;
    float       recess_depth;
    uint32_t    ring_vertex_count;
    float       torn_edge_skirt_width;
    const char *interior_material;
};

constexpr uint32_t kMaskBit(uint32_t p) { return 1u << p; }

const CutCapTemplate kCutCapTemplates[TK_ADMG_CUT_CAP_COUNT] = {
    {
        TK_ADMG_CAP_NECK_COLLAR, "neck_collar",
        TK_ADMG_PART_TORSO_FRONT, TK_ADMG_PART_HEAD,
        kMaskBit(TK_ADMG_PART_HEAD),
        {0.0f, 1.48f, 0.0f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f},
        0.068f, 0.062f, 0.032f, 12u, 0.014f, "fresh_blood_neck_core"
    },
    {
        TK_ADMG_CAP_HEAD_CROWN_CRUSH, "head_crown_crush",
        TK_ADMG_PART_TORSO_FRONT, TK_ADMG_PART_HEAD,
        kMaskBit(TK_ADMG_PART_HEAD),
        {0.0f, 1.56f, 0.01f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f},
        0.082f, 0.088f, 0.040f, 14u, 0.018f, "fresh_blood_cranial_cavity"
    },
    {
        TK_ADMG_CAP_WAIST_BISECT, "waist_bisect",
        TK_ADMG_PART_PELVIS, TK_ADMG_PART_TORSO_FRONT,
        kMaskBit(0u) | kMaskBit(1u) | kMaskBit(2u) | kMaskBit(4u) | kMaskBit(5u) |
            kMaskBit(6u) | kMaskBit(7u) | kMaskBit(8u) | kMaskBit(9u),
        {0.0f, 1.02f, 0.0f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f},
        0.168f, 0.118f, 0.055f, 16u, 0.024f, "fresh_blood_visceral_core"
    },
    {
        TK_ADMG_CAP_CHEST_CAVITY, "chest_cavity",
        TK_ADMG_PART_TORSO_BACK, TK_ADMG_PART_TORSO_FRONT,
        kMaskBit(TK_ADMG_PART_TORSO_FRONT),
        {0.0f, 1.26f, 0.08f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f},
        0.145f, 0.135f, 0.060f, 16u, 0.022f, "fresh_blood_thoracic_cavity"
    },
    {
        TK_ADMG_CAP_L_SHOULDER_SOCKET, "l_shoulder_socket",
        TK_ADMG_PART_TORSO_FRONT, TK_ADMG_PART_L_UPPER_ARM,
        kMaskBit(4u) | kMaskBit(5u) | kMaskBit(6u),
        {-0.21f, 1.38f, 0.0f}, {-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f},
        0.072f, 0.068f, 0.036f, 12u, 0.016f, "fresh_blood_limb_socket"
    },
    {
        TK_ADMG_CAP_R_SHOULDER_SOCKET, "r_shoulder_socket",
        TK_ADMG_PART_TORSO_FRONT, TK_ADMG_PART_R_UPPER_ARM,
        kMaskBit(7u) | kMaskBit(8u) | kMaskBit(9u),
        {0.21f, 1.38f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f},
        0.072f, 0.068f, 0.036f, 12u, 0.016f, "fresh_blood_limb_socket"
    },
    {
        TK_ADMG_CAP_L_ELBOW_JOINT, "l_elbow_joint",
        TK_ADMG_PART_L_UPPER_ARM, TK_ADMG_PART_L_FOREARM,
        kMaskBit(5u) | kMaskBit(6u),
        {-0.26f, 1.12f, 0.0f}, {0.0f, -1.0f, 0.0f}, {1.0f, 0.0f, 0.0f},
        0.052f, 0.050f, 0.026f, 12u, 0.012f, "fresh_blood_limb_joint"
    },
    {
        TK_ADMG_CAP_R_ELBOW_JOINT, "r_elbow_joint",
        TK_ADMG_PART_R_UPPER_ARM, TK_ADMG_PART_R_FOREARM,
        kMaskBit(8u) | kMaskBit(9u),
        {0.26f, 1.12f, 0.0f}, {0.0f, -1.0f, 0.0f}, {1.0f, 0.0f, 0.0f},
        0.052f, 0.050f, 0.026f, 12u, 0.012f, "fresh_blood_limb_joint"
    },
    {
        TK_ADMG_CAP_L_WRIST_JOINT, "l_wrist_joint",
        TK_ADMG_PART_L_FOREARM, TK_ADMG_PART_L_HAND,
        kMaskBit(6u),
        {-0.29f, 0.86f, 0.0f}, {0.0f, -1.0f, 0.0f}, {1.0f, 0.0f, 0.0f},
        0.038f, 0.032f, 0.018f, 10u, 0.008f, "fresh_blood_limb_joint"
    },
    {
        TK_ADMG_CAP_R_WRIST_JOINT, "r_wrist_joint",
        TK_ADMG_PART_R_FOREARM, TK_ADMG_PART_R_HAND,
        kMaskBit(9u),
        {0.29f, 0.86f, 0.0f}, {0.0f, -1.0f, 0.0f}, {1.0f, 0.0f, 0.0f},
        0.038f, 0.032f, 0.018f, 10u, 0.008f, "fresh_blood_limb_joint"
    },
    {
        TK_ADMG_CAP_L_HIP_SOCKET, "l_hip_socket",
        TK_ADMG_PART_PELVIS, TK_ADMG_PART_L_THIGH,
        kMaskBit(10u) | kMaskBit(11u) | kMaskBit(12u),
        {-0.11f, 0.90f, 0.0f}, {0.0f, -1.0f, 0.0f}, {1.0f, 0.0f, 0.0f},
        0.088f, 0.084f, 0.042f, 14u, 0.018f, "fresh_blood_limb_socket"
    },
    {
        TK_ADMG_CAP_R_HIP_SOCKET, "r_hip_socket",
        TK_ADMG_PART_PELVIS, TK_ADMG_PART_R_THIGH,
        kMaskBit(13u) | kMaskBit(14u) | kMaskBit(15u),
        {0.11f, 0.90f, 0.0f}, {0.0f, -1.0f, 0.0f}, {1.0f, 0.0f, 0.0f},
        0.088f, 0.084f, 0.042f, 14u, 0.018f, "fresh_blood_limb_socket"
    }
};

/* Nominal bone height extents used for rest-pose cylindrical/planar projection. */
const float kPartHeightMeters[TK_ADMG_PART_COUNT] = {
    0.26f, /* HEAD */
    0.46f, /* TORSO_FRONT */
    0.46f, /* TORSO_BACK */
    0.24f, /* PELVIS */
    0.32f, /* L_UPPER_ARM */
    0.28f, /* L_FOREARM */
    0.18f, /* L_HAND */
    0.32f, /* R_UPPER_ARM */
    0.28f, /* R_FOREARM */
    0.18f, /* R_HAND */
    0.44f, /* L_THIGH */
    0.42f, /* L_SHIN */
    0.20f, /* L_FOOT */
    0.44f, /* R_THIGH */
    0.42f, /* R_SHIN */
    0.20f  /* R_FOOT */
};

/* =========================================================================
 * Lightweight Vector / Quaternion / Hashing Utilities
 * ========================================================================= */

struct Vec3 {
    float x, y, z;
};

inline float clampf(float v, float lo, float hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

inline uint8_t to_u8(float v) {
    const float c = clampf(v, 0.0f, 1.0f);
    return static_cast<uint8_t>(std::lround(c * 255.0f));
}

inline Vec3 v3_add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 v3_sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 v3_scale(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float v3_dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 v3_cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float v3_len(Vec3 a) { return std::sqrt(v3_dot(a, a)); }
inline Vec3 v3_norm(Vec3 a, Vec3 fallback) {
    const float l = v3_len(a);
    if (!std::isfinite(l) || l < 1e-7f) return fallback;
    const float inv = 1.0f / l;
    return {a.x * inv, a.y * inv, a.z * inv};
}

inline Vec3 load_v3(const float a[3]) { return {a[0], a[1], a[2]}; }
inline void store_v3(Vec3 v, float out[3]) { out[0] = v.x; out[1] = v.y; out[2] = v.z; }

inline TkAdmgPose3D identity_pose() {
    TkAdmgPose3D p{};
    p.position[0] = 0.0f; p.position[1] = 0.0f; p.position[2] = 0.0f;
    p.rotation_quat[0] = 1.0f; p.rotation_quat[1] = 0.0f;
    p.rotation_quat[2] = 0.0f; p.rotation_quat[3] = 0.0f;
    p.scale[0] = 1.0f; p.scale[1] = 1.0f; p.scale[2] = 1.0f;
    return p;
}

inline void sanitize_pose(const TkAdmgPose3D &in, TkAdmgPose3D &out) {
    out = in;
    const float qn = std::sqrt(
        out.rotation_quat[0] * out.rotation_quat[0] +
        out.rotation_quat[1] * out.rotation_quat[1] +
        out.rotation_quat[2] * out.rotation_quat[2] +
        out.rotation_quat[3] * out.rotation_quat[3]);
    if (!std::isfinite(qn) || qn < 1e-6f) {
        out.rotation_quat[0] = 1.0f;
        out.rotation_quat[1] = 0.0f;
        out.rotation_quat[2] = 0.0f;
        out.rotation_quat[3] = 0.0f;
    } else {
        const float inv = 1.0f / qn;
        for (int i = 0; i < 4; ++i) out.rotation_quat[i] *= inv;
    }
    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(out.position[i])) out.position[i] = 0.0f;
        if (!std::isfinite(out.scale[i]) || std::fabs(out.scale[i]) < 1e-5f) {
            out.scale[i] = 1.0f;
        }
    }
}

inline Vec3 quat_rotate(const float q[4], Vec3 v) {
    const float qw = q[0];
    const Vec3 qv{q[1], q[2], q[3]};
    const Vec3 t = v3_scale(v3_cross(qv, v), 2.0f);
    return v3_add(v3_add(v, v3_scale(t, qw)), v3_cross(qv, t));
}

inline Vec3 quat_inv_rotate(const float q[4], Vec3 v) {
    const float qconj[4] = {q[0], -q[1], -q[2], -q[3]};
    return quat_rotate(qconj, v);
}

inline Vec3 pose_transform_point(const TkAdmgPose3D &pose, Vec3 local_p) {
    const Vec3 scaled{local_p.x * pose.scale[0],
                      local_p.y * pose.scale[1],
                      local_p.z * pose.scale[2]};
    return v3_add(load_v3(pose.position), quat_rotate(pose.rotation_quat, scaled));
}

inline Vec3 pose_inv_transform_point(const TkAdmgPose3D &pose, Vec3 world_p) {
    const Vec3 d = v3_sub(world_p, load_v3(pose.position));
    const Vec3 r = quat_inv_rotate(pose.rotation_quat, d);
    return {r.x / pose.scale[0], r.y / pose.scale[1], r.z / pose.scale[2]};
}

inline Vec3 pose_transform_normal(const TkAdmgPose3D &pose, Vec3 local_n) {
    const Vec3 inv_s{local_n.x / pose.scale[0],
                     local_n.y / pose.scale[1],
                     local_n.z / pose.scale[2]};
    return v3_norm(quat_rotate(pose.rotation_quat, inv_s), {0.0f, 0.0f, 1.0f});
}

inline Vec3 pose_inv_transform_normal(const TkAdmgPose3D &pose, Vec3 world_n) {
    const Vec3 r = quat_inv_rotate(pose.rotation_quat, world_n);
    const Vec3 s{r.x * pose.scale[0], r.y * pose.scale[1], r.z * pose.scale[2]};
    return v3_norm(s, {0.0f, 0.0f, 1.0f});
}

inline Vec3 pose_transform_tangent(const TkAdmgPose3D &pose, Vec3 local_t) {
    const Vec3 s{local_t.x * pose.scale[0],
                 local_t.y * pose.scale[1],
                 local_t.z * pose.scale[2]};
    return v3_norm(quat_rotate(pose.rotation_quat, s), {1.0f, 0.0f, 0.0f});
}

inline bool hex_equals_ci(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (std::tolower(static_cast<unsigned char>(*a)) !=
            std::tolower(static_cast<unsigned char>(*b))) {
            return false;
        }
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

inline uint64_t splitmix64(uint64_t &x) {
    uint64_t z = (x += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

inline float rng_unit(uint64_t &state) {
    return static_cast<float>(splitmix64(state) >> 40) * (1.0f / 16777216.0f);
}

inline bool is_pose_zero_quat(const TkAdmgPose3D &p) {
    const float q2 = p.rotation_quat[0] * p.rotation_quat[0] +
                     p.rotation_quat[1] * p.rotation_quat[1] +
                     p.rotation_quat[2] * p.rotation_quat[2] +
                     p.rotation_quat[3] * p.rotation_quat[3];
    return q2 < 1e-8f;
}

/* =========================================================================
 * Internal Runtime State (Fixed 16 MiB 4-Fighter Pool)
 * ========================================================================= */

struct ActiveDrip {
    uint32_t part_id;
    float    u_local;
    float    v_local;
    Vec3     bone_local_normal;
    float    pigment;
    float    wetness;
    float    age_sec;
    float    radius_px;
    bool     active;
};

struct FighterChartSlot {
    bool                 occupied = false;
    uint32_t             actor_slot = 0u;
    uint32_t             spawn_generation = 0u;
    uint32_t             char_id = 0u;
    uint32_t             costume_id = 0u;
    TkAdmgPose3D         bone_poses[TK_ADMG_PART_COUNT];
    TkAdmgActorMasks     masks{};
    bool                 part_dirty[TK_ADMG_PART_COUNT]{};
    float                dry_dt_accum = 0.0f;
    std::vector<TkAdmgWoundAnchor> wounds;
    std::vector<ActiveDrip>        drips;

    void reset_poses_and_masks(uint32_t slot, uint32_t gen, uint32_t cid) {
        actor_slot = slot;
        spawn_generation = gen;
        char_id = cid;
        for (uint32_t p = 0u; p < TK_ADMG_PART_COUNT; ++p) {
            bone_poses[p] = identity_pose();
            part_dirty[p] = false;
            masks.part_ray_masks[p] = TK_ADMG_RAY_MASK_ALL_VISIBLE;
        }
        masks.actor_slot = slot;
        masks.spawn_generation = gen;
        masks.char_id = cid;
        masks.attached_part_mask = TK_ADMG_ALL_PARTS_MASK;
        masks.visible_geometry_mask = TK_ADMG_ALL_PARTS_MASK;
        masks.camera_hidden_mask = 0u;
        masks.active_cut_cap_mask = 0u;
        masks.blas_part_mask = TK_ADMG_ALL_PARTS_MASK;
        masks.blas_cut_cap_mask = 0u;
        masks.shadow_cast_mask = TK_ADMG_ALL_PARTS_MASK;
        masks.ray_receive_mask = TK_ADMG_ALL_PARTS_MASK;
        masks.topology_epoch = 1u;
        masks.blas_generation = 1u;
        masks.blas_rebuild_required = false;
        masks.active_detached_count = 0u;
        dry_dt_accum = 0.0f;
        wounds.clear();
        drips.clear();
    }
};

} /* anonymous namespace */

struct TkAdmgContext {
    bool                             blood_enabled = true;
    uint64_t                         match_epoch = 1u;
    uint64_t                         cut_epoch = 0u;
    uint32_t                         next_detached_id = 1u;
    TkAdmgOverlayState               overlay{};
    TkAdmgBudgetStats                stats{};
    std::array<FighterChartSlot, TK_ADMG_MAX_ACTIVE_FIGHTERS> slots{};
    /* Single fixed 16 MiB RGBA8 backing store: 4 fighters x 1024x1024 x 4 bytes. */
    std::vector<uint8_t>             atlas_pool_rgba8;
    std::vector<TkAdmgDetachedLimb>  detached_limbs;

    TkAdmgContext() {
        atlas_pool_rgba8.assign(TK_ADMG_TOTAL_BUDGET_BYTES, 0u);
        stats.allocated_atlas_bytes = atlas_pool_rgba8.size();
        stats.max_chart_slots = TK_ADMG_MAX_ACTIVE_FIGHTERS;
        overlay.char_id = -1;
        for (auto &s : slots) {
            s.wounds.reserve(TK_ADMG_MAX_WOUNDS_PER_ACTOR);
            s.drips.reserve(TK_ADMG_MAX_ACTIVE_DRIPS_PER_ACTOR);
        }
        detached_limbs.reserve(TK_ADMG_MAX_DETACHED_LIMBS);
    }

    uint8_t *slot_buffer(uint32_t pool_idx) {
        return atlas_pool_rgba8.data() + static_cast<size_t>(pool_idx) * TK_ADMG_PER_FIGHTER_BYTES;
    }

    const uint8_t *slot_buffer(uint32_t pool_idx) const {
        return atlas_pool_rgba8.data() + static_cast<size_t>(pool_idx) * TK_ADMG_PER_FIGHTER_BYTES;
    }

    int find_pool_slot(uint32_t actor_slot) const {
        for (uint32_t i = 0u; i < TK_ADMG_MAX_ACTIVE_FIGHTERS; ++i) {
            if (slots[i].occupied && slots[i].actor_slot == actor_slot) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    void refresh_live_counters() {
        uint32_t act_slots = 0u;
        uint32_t act_wounds = 0u;
        uint32_t act_drips = 0u;
        for (uint32_t i = 0u; i < TK_ADMG_MAX_ACTIVE_FIGHTERS; ++i) {
            if (!slots[i].occupied) continue;
            act_slots++;
            act_wounds += static_cast<uint32_t>(slots[i].wounds.size());
            for (const auto &d : slots[i].drips) {
                if (d.active) act_drips++;
            }
        }
        stats.active_chart_slots = act_slots;
        stats.active_wounds = act_wounds;
        stats.active_drips = act_drips;
    }
};

namespace {

/* =========================================================================
 * Atlas Painting & Gutter Dilation (Strictly Bounded Inside outer_rect)
 * ========================================================================= */

void dilate_rect_gutters(uint8_t *rgba, const TkAdmgChartRect &r) {
    const uint32_t x0 = r.px_x;
    const uint32_t y0 = r.px_y;
    const uint32_t x1 = r.px_x + r.px_w - 1u;
    const uint32_t y1 = r.px_y + r.px_h - 1u;
    const uint32_t ox0 = r.outer_x;
    const uint32_t oy0 = r.outer_y;
    const uint32_t ox1 = r.outer_x + r.outer_w - 1u;
    const uint32_t oy1 = r.outer_y + r.outer_h - 1u;

    auto px_at = [rgba](uint32_t x, uint32_t y) -> uint8_t * {
        return rgba + (static_cast<size_t>(y) * TK_ADMG_ATLAS_DIM + x) * TK_ADMG_TEXEL_BYTES;
    };

    /* Left & right gutters */
    for (uint32_t y = y0; y <= y1; ++y) {
        const uint8_t *src_l = px_at(x0, y);
        for (uint32_t x = ox0; x < x0; ++x) std::memcpy(px_at(x, y), src_l, 4u);
        const uint8_t *src_r = px_at(x1, y);
        for (uint32_t x = x1 + 1u; x <= ox1; ++x) std::memcpy(px_at(x, y), src_r, 4u);
    }
    /* Top & bottom gutters (spanning full outer width including corners) */
    for (uint32_t x = ox0; x <= ox1; ++x) {
        const uint8_t *src_t = px_at(x, y0);
        for (uint32_t y = oy0; y < y0; ++y) std::memcpy(px_at(x, y), src_t, 4u);
        const uint8_t *src_b = px_at(x, y1);
        for (uint32_t y = y1 + 1u; y <= oy1; ++y) std::memcpy(px_at(x, y), src_b, 4u);
    }
}

void paint_disk_in_rect(uint8_t *rgba,
                        const TkAdmgChartRect &rect,
                        float u_local,
                        float v_local,
                        float rad_px,
                        float pigment,
                        float wetness,
                        float wound_depth,
                        float age_norm,
                        uint64_t seed,
                        bool organic_edge,
                        bool write_depth) {
    const float cx = static_cast<float>(rect.px_x) + clampf(u_local, 0.0f, 1.0f) * static_cast<float>(rect.px_w);
    const float cy = static_cast<float>(rect.px_y) + clampf(v_local, 0.0f, 1.0f) * static_cast<float>(rect.px_h);
    const float eff_rad_base = std::max(1.25f, rad_px);

    const int32_t ix0 = std::max(static_cast<int32_t>(rect.px_x),
                                 static_cast<int32_t>(std::floor(cx - eff_rad_base * 1.3f - 1.0f)));
    const int32_t ix1 = std::min(static_cast<int32_t>(rect.px_x + rect.px_w),
                                 static_cast<int32_t>(std::ceil(cx + eff_rad_base * 1.3f + 1.0f)));
    const int32_t iy0 = std::max(static_cast<int32_t>(rect.px_y),
                                 static_cast<int32_t>(std::floor(cy - eff_rad_base * 1.3f - 1.0f)));
    const int32_t iy1 = std::min(static_cast<int32_t>(rect.px_y + rect.px_h),
                                 static_cast<int32_t>(std::ceil(cy + eff_rad_base * 1.3f + 1.0f)));

    uint64_t st = seed ^ 0xA5A5A5A5ULL;
    const float ph = rng_unit(st) * kTwoPi;

    for (int32_t y = iy0; y < iy1; ++y) {
        for (int32_t x = ix0; x < ix1; ++x) {
            const float dx = (static_cast<float>(x) + 0.5f) - cx;
            const float dy = (static_cast<float>(y) + 0.5f) - cy;
            const float r = std::sqrt(dx * dx + dy * dy);
            float eff_r = eff_rad_base;
            if (organic_edge) {
                const float ang = std::atan2(dy, dx);
                eff_r = eff_rad_base * (1.0f + 0.20f * std::sin(3.0f * ang + ph));
            }
            if (r >= eff_r) continue;

            const float w = 1.0f - (r / std::max(eff_r, 1e-4f));
            const float soft = w * (2.0f - w); /* smooth falloff */

            uint8_t *px = rgba + (static_cast<size_t>(y) * TK_ADMG_ATLAS_DIM + static_cast<size_t>(x)) * TK_ADMG_TEXEL_BYTES;
            const float cur_p = static_cast<float>(px[0]) / 255.0f;
            const float cur_w = static_cast<float>(px[1]) / 255.0f;
            const float cur_d = static_cast<float>(px[2]) / 255.0f;
            const float cur_a = static_cast<float>(px[3]) / 255.0f;

            const float new_p = std::max(cur_p, pigment * soft);
            const float new_w = std::max(cur_w, wetness * soft);
            const float new_d = write_depth ? std::max(cur_d, wound_depth * w * w) : cur_d;
            const float new_a = (cur_p > 1e-4f) ? std::min(cur_a, age_norm) : age_norm;

            px[0] = to_u8(new_p);
            px[1] = to_u8(new_w);
            px[2] = to_u8(new_d);
            px[3] = to_u8(new_a);
        }
    }

    dilate_rect_gutters(rgba, rect);
}

void project_bone_local_to_chart_uv(uint32_t part_id,
                                    Vec3 local_p,
                                    Vec3 local_n,
                                    float out_local_uv[2]) {
    const float h = (part_id < TK_ADMG_PART_COUNT) ? kPartHeightMeters[part_id] : 0.35f;
    const float radial = std::sqrt(local_p.x * local_p.x + local_p.z * local_p.z);
    const float ax = (radial > 1e-4f) ? local_p.x : local_n.x;
    const float az = (radial > 1e-4f) ? local_p.z : local_n.z;
    const float theta = std::atan2(ax, az); /* [-pi, pi] */
    const float u = clampf(0.5f + (theta / kTwoPi) * 0.84f, 0.06f, 0.94f);
    const float v = clampf(0.5f - (local_p.y / std::max(h, 0.1f)), 0.06f, 0.94f);
    out_local_uv[0] = u;
    out_local_uv[1] = v;
}

void local_uv_to_atlas_uv(const TkAdmgChartRect &rect,
                          float u_local,
                          float v_local,
                          float out_aux_uv[2]) {
    const float ul = clampf(u_local, 0.0f, 1.0f);
    const float vl = clampf(v_local, 0.0f, 1.0f);
    out_aux_uv[0] = rect.u_min + ul * (rect.u_max - rect.u_min);
    out_aux_uv[1] = rect.v_min + vl * (rect.v_max - rect.v_min);
}

const TkAdmgDripEdge *find_drip_edge(uint32_t from_part, TkAdmgChartEdge from_edge) {
    for (uint32_t i = 0u; i < TK_ADMG_DRIP_EDGE_COUNT; ++i) {
        if (kDripEdges[i].from_part == from_part && kDripEdges[i].from_edge == from_edge) {
            return &kDripEdges[i];
        }
    }
    return nullptr;
}

void clear_slot_atlas(TkAdmgContext *ctx, uint32_t pool_idx) {
    std::memset(ctx->slot_buffer(pool_idx), 0, TK_ADMG_PER_FIGHTER_BYTES);
    for (uint32_t p = 0u; p < TK_ADMG_PART_COUNT; ++p) {
        ctx->slots[pool_idx].part_dirty[p] = false;
    }
    ctx->slots[pool_idx].dry_dt_accum = 0.0f;
}

void remove_detached_for_actor(TkAdmgContext *ctx, uint32_t actor_slot) {
    ctx->detached_limbs.erase(
        std::remove_if(ctx->detached_limbs.begin(), ctx->detached_limbs.end(),
                       [actor_slot](const TkAdmgDetachedLimb &d) {
                           return d.source_actor_slot == actor_slot;
                       }),
        ctx->detached_limbs.end());
}

void update_slot_detached_counts(TkAdmgContext *ctx) {
    for (uint32_t i = 0u; i < TK_ADMG_MAX_ACTIVE_FIGHTERS; ++i) {
        if (!ctx->slots[i].occupied) continue;
        uint32_t cnt = 0u;
        for (const auto &d : ctx->detached_limbs) {
            if (d.active && d.source_actor_slot == ctx->slots[i].actor_slot) {
                cnt++;
            }
        }
        ctx->slots[i].masks.active_detached_count = cnt;
    }
}

void clear_all_damage_state(TkAdmgContext *ctx) {
    std::memset(ctx->atlas_pool_rgba8.data(), 0, ctx->atlas_pool_rgba8.size());
    ctx->detached_limbs.clear();
    for (uint32_t i = 0u; i < TK_ADMG_MAX_ACTIVE_FIGHTERS; ++i) {
        auto &s = ctx->slots[i];
        if (!s.occupied) continue;
        s.wounds.clear();
        s.drips.clear();
        for (uint32_t p = 0u; p < TK_ADMG_PART_COUNT; ++p) {
            s.part_dirty[p] = false;
            s.masks.part_ray_masks[p] = TK_ADMG_RAY_MASK_ALL_VISIBLE;
        }
        s.dry_dt_accum = 0.0f;
        s.masks.attached_part_mask = TK_ADMG_ALL_PARTS_MASK;
        s.masks.visible_geometry_mask = TK_ADMG_ALL_PARTS_MASK & ~s.masks.camera_hidden_mask;
        s.masks.active_cut_cap_mask = 0u;
        s.masks.blas_part_mask = TK_ADMG_ALL_PARTS_MASK;
        s.masks.blas_cut_cap_mask = 0u;
        s.masks.shadow_cast_mask = TK_ADMG_ALL_PARTS_MASK;
        s.masks.ray_receive_mask = TK_ADMG_ALL_PARTS_MASK;
        s.masks.blas_rebuild_required = false;
        s.masks.active_detached_count = 0u;
        s.masks.topology_epoch++;
        s.masks.blas_generation++;
    }
    ctx->refresh_live_counters();
}

} /* anonymous namespace */

/* =========================================================================
 * Static Registry, GAME.EXE Verification & JSON Registry Validator
 * ========================================================================= */

const TkAdmgFighterSpec *tk_actor_damage_get_fighter_spec(uint32_t char_id) {
    if (char_id >= TK_ADMG_FIGHTER_COUNT) return nullptr;
    return &kFighterSpecs[char_id];
}

const TkAdmgFighterSpec *tk_actor_damage_find_fighter_by_fid(int16_t cd_file_id) {
    for (uint32_t i = 0u; i < TK_ADMG_FIGHTER_COUNT; ++i) {
        if (kFighterSpecs[i].cd_file_id == cd_file_id) return &kFighterSpecs[i];
    }
    return nullptr;
}

const TkAdmgFighterSpec *tk_actor_damage_find_fighter_by_overlay_hash(const char *sha256_hex) {
    if (!sha256_hex) return nullptr;
    for (uint32_t i = 0u; i < TK_ADMG_FIGHTER_COUNT; ++i) {
        if (hex_equals_ci(kFighterSpecs[i].overlay_sha256_hex, sha256_hex)) {
            return &kFighterSpecs[i];
        }
    }
    return nullptr;
}

bool tk_actor_damage_verify_game_exe_fids(const uint8_t *game_exe_bytes,
                                          size_t byte_len,
                                          uint32_t *out_first_mismatch_char_id) {
    if (!game_exe_bytes) return false;
    const size_t table_end = static_cast<size_t>(TK_ADMG_G_KILL_OVERLAY_FIDS_OFFSET) +
                             TK_ADMG_FIGHTER_COUNT * 2u;
    if (byte_len < table_end) return false;

    for (uint32_t cid = 0u; cid < TK_ADMG_FIGHTER_COUNT; ++cid) {
        const size_t off = static_cast<size_t>(TK_ADMG_G_KILL_OVERLAY_FIDS_OFFSET) + cid * 2u;
        const uint16_t raw = static_cast<uint16_t>(game_exe_bytes[off]) |
                             (static_cast<uint16_t>(game_exe_bytes[off + 1u]) << 8u);
        const int16_t fid = static_cast<int16_t>(raw);
        if (fid != kFighterSpecs[cid].cd_file_id) {
            if (out_first_mismatch_char_id) *out_first_mismatch_char_id = cid;
            return false;
        }
    }
    return true;
}

bool tk_actor_damage_get_part_chart(uint32_t char_id,
                                    uint32_t part_id,
                                    TkAdmgChartRect *out_rect) {
    if (!out_rect || char_id >= TK_ADMG_FIGHTER_COUNT || part_id >= TK_ADMG_PART_COUNT) {
        return false;
    }
    const FighterGridLayout &lay = kFighterLayouts[char_id];
    const uint32_t row = part_id / 4u;
    const uint32_t col = part_id % 4u;

    uint32_t oy = 0u;
    for (uint32_t r = 0u; r < row; ++r) oy += lay.row_heights[r];
    uint32_t ox = 0u;
    for (uint32_t c = 0u; c < col; ++c) ox += lay.col_widths[row][c];

    const uint32_t ow = lay.col_widths[row][col];
    const uint32_t oh = lay.row_heights[row];
    const uint32_t gut = TK_ADMG_MIN_GUTTER_PX;

    out_rect->part_id = part_id;
    out_rect->outer_x = ox;
    out_rect->outer_y = oy;
    out_rect->outer_w = ow;
    out_rect->outer_h = oh;
    out_rect->gutter_px = gut;
    out_rect->px_x = ox + gut;
    out_rect->px_y = oy + gut;
    out_rect->px_w = ow - 2u * gut;
    out_rect->px_h = oh - 2u * gut;

    const float inv = 1.0f / static_cast<float>(TK_ADMG_ATLAS_DIM);
    out_rect->u_min = static_cast<float>(out_rect->px_x) * inv;
    out_rect->v_min = static_cast<float>(out_rect->px_y) * inv;
    out_rect->u_max = static_cast<float>(out_rect->px_x + out_rect->px_w) * inv;
    out_rect->v_max = static_cast<float>(out_rect->px_y + out_rect->px_h) * inv;
    return true;
}

bool tk_actor_damage_get_cut_cap_def(uint32_t char_id,
                                     uint32_t cap_id,
                                     TkAdmgCutCapDef *out_cap) {
    if (!out_cap || char_id >= TK_ADMG_FIGHTER_COUNT || cap_id >= TK_ADMG_CUT_CAP_COUNT) {
        return false;
    }
    const TkAdmgFighterSpec &f = kFighterSpecs[char_id];
    const CutCapTemplate &t = kCutCapTemplates[cap_id];

    out_cap->cap_id = t.cap_id;
    out_cap->name = t.name;
    out_cap->stump_part_id = t.stump_part_id;
    out_cap->detached_root_part_id = t.detached_root_part_id;
    out_cap->detached_part_mask = t.detached_part_mask;
    out_cap->rest_center[0] = t.rest_center[0] * f.body_scale[0];
    out_cap->rest_center[1] = t.rest_center[1] * f.body_scale[1];
    out_cap->rest_center[2] = t.rest_center[2] * f.body_scale[2];
    if (char_id == TK_ADMG_CHAR_THE_IMP &&
        (cap_id == TK_ADMG_CAP_L_HIP_SOCKET || cap_id == TK_ADMG_CAP_R_HIP_SOCKET)) {
        out_cap->rest_center[1] += 0.06f;
    }

    for (int i = 0; i < 3; ++i) {
        out_cap->stump_normal[i] = t.stump_normal[i];
        out_cap->detached_normal[i] = -t.stump_normal[i];
        out_cap->tangent[i] = t.tangent[i];
    }
    out_cap->radius_a = t.radius_a * f.body_scale[0];
    out_cap->radius_b = t.radius_b * f.body_scale[2];
    out_cap->recess_depth = t.recess_depth;
    out_cap->ring_vertex_count = t.ring_vertex_count;
    out_cap->torn_edge_skirt_width = t.torn_edge_skirt_width;
    out_cap->interior_material = t.interior_material;

    const uint32_t ox = cap_id * TK_ADMG_CAP_CELL_PX;
    const uint32_t oy = TK_ADMG_CAP_BAND_Y_PX;
    const uint32_t gut = TK_ADMG_MIN_GUTTER_PX;
    TkAdmgChartRect &r = out_cap->cap_uv_rect;
    r.part_id = TK_ADMG_PART_COUNT + cap_id;
    r.outer_x = ox;
    r.outer_y = oy;
    r.outer_w = TK_ADMG_CAP_CELL_PX;
    r.outer_h = TK_ADMG_CAP_CELL_PX;
    r.gutter_px = gut;
    r.px_x = ox + gut;
    r.px_y = oy + gut;
    r.px_w = TK_ADMG_CAP_CELL_PX - 2u * gut;
    r.px_h = TK_ADMG_CAP_CELL_PX - 2u * gut;
    const float inv = 1.0f / static_cast<float>(TK_ADMG_ATLAS_DIM);
    r.u_min = static_cast<float>(r.px_x) * inv;
    r.v_min = static_cast<float>(r.px_y) * inv;
    r.u_max = static_cast<float>(r.px_x + r.px_w) * inv;
    r.v_max = static_cast<float>(r.px_y + r.px_h) * inv;
    return true;
}

bool tk_actor_damage_validate_chart_layout(uint32_t char_id) {
    if (char_id >= TK_ADMG_FIGHTER_COUNT) return false;

    std::vector<TkAdmgChartRect> all;
    all.reserve(TK_ADMG_PART_COUNT + TK_ADMG_CUT_CAP_COUNT);

    for (uint32_t p = 0u; p < TK_ADMG_PART_COUNT; ++p) {
        TkAdmgChartRect r{};
        if (!tk_actor_damage_get_part_chart(char_id, p, &r)) return false;
        all.push_back(r);
    }
    for (uint32_t c = 0u; c < TK_ADMG_CUT_CAP_COUNT; ++c) {
        TkAdmgCutCapDef cap{};
        if (!tk_actor_damage_get_cut_cap_def(char_id, c, &cap)) return false;
        all.push_back(cap.cap_uv_rect);
    }

    for (size_t i = 0u; i < all.size(); ++i) {
        const auto &a = all[i];
        if (a.gutter_px < TK_ADMG_MIN_GUTTER_PX) return false;
        if (a.outer_x + a.outer_w > TK_ADMG_ATLAS_DIM) return false;
        if (a.outer_y + a.outer_h > TK_ADMG_ATLAS_DIM) return false;
        if (a.px_x < a.outer_x + a.gutter_px || a.px_y < a.outer_y + a.gutter_px) return false;
        if (a.px_x + a.px_w + a.gutter_px > a.outer_x + a.outer_w) return false;
        if (a.px_y + a.px_h + a.gutter_px > a.outer_y + a.outer_h) return false;

        for (size_t j = i + 1u; j < all.size(); ++j) {
            const auto &b = all[j];
            /* Outer rects must be completely disjoint (guarantees >= 2*gutter between usable rects). */
            const bool sep_x = (a.outer_x + a.outer_w <= b.outer_x) || (b.outer_x + b.outer_w <= a.outer_x);
            const bool sep_y = (a.outer_y + a.outer_h <= b.outer_y) || (b.outer_y + b.outer_h <= a.outer_y);
            if (!sep_x && !sep_y) return false;
        }
    }
    return true;
}

bool tk_actor_damage_verify_json_registry_file(const char *json_path,
                                               char *out_err,
                                               size_t out_err_cap) {
    auto fail = [out_err, out_err_cap](const std::string &msg) -> bool {
        if (out_err && out_err_cap > 0u) {
            std::snprintf(out_err, out_err_cap, "%s", msg.c_str());
        }
        return false;
    };

    if (!json_path) return fail("null json_path");
    std::ifstream ifs(json_path, std::ios::binary);
    if (!ifs.is_open()) return fail(std::string("failed to open ") + json_path);
    std::ostringstream oss;
    oss << ifs.rdbuf();
    const std::string text = oss.str();

    auto must_contain = [&](const std::string &needle, const std::string &label) -> bool {
        if (text.find(needle) == std::string::npos) {
            return fail("missing expected JSON entry for " + label + ": " + needle);
        }
        return true;
    };

    if (!must_contain("\"revision_key\": \"tk-us-19981013-uncensored\"", "revision_key")) return false;
    if (!must_contain("\"contains_game_pixels\": false", "contains_game_pixels")) return false;
    if (!must_contain("\"per_fighter_dim\": 1024", "per_fighter_dim")) return false;
    if (!must_contain("\"max_active_fighters\": 4", "max_active_fighters")) return false;
    if (!must_contain("\"total_budget_bytes\": 16777216", "total_budget_bytes")) return false;
    if (!must_contain("\"min_seam_gutter_px\": 4", "min_seam_gutter_px")) return false;
    if (!must_contain("\"zero_left_right_uv_overlap\": true", "zero_left_right_uv_overlap")) return false;
    if (!must_contain("\"forbid_infer_from_camera_hidden_limb\": true", "camera_hide_guard")) return false;
    if (!must_contain("\"fighter_count\": 11", "fighter_count")) return false;
    if (!must_contain(TK_ADMG_PRACTICE_SHA256, "practice_overlay_sha256")) return false;

    /* Verify every single fighter char_id 0..10 appears in order with exact FID, overlay_id, SHA-256, and part rects. */
    size_t prev_pos = 0u;
    for (uint32_t cid = 0u; cid < TK_ADMG_FIGHTER_COUNT; ++cid) {
        const TkAdmgFighterSpec &f = kFighterSpecs[cid];
        char fid_buf[16];
        std::snprintf(fid_buf, sizeof(fid_buf), "0x%03X", static_cast<unsigned>(f.cd_file_id));

        const std::string cid_tok = "\"char_id\": " + std::to_string(cid);
        const size_t pos = text.find(cid_tok, prev_pos);
        if (pos == std::string::npos) {
            return fail("missing or out-of-order fighter " + cid_tok);
        }
        prev_pos = pos + cid_tok.size();

        const size_t next_cid = (cid + 1u < TK_ADMG_FIGHTER_COUNT)
            ? text.find("\"char_id\": " + std::to_string(cid + 1u), prev_pos)
            : text.size();
        const std::string slice = text.substr(pos, (next_cid == std::string::npos ? text.size() : next_cid) - pos);

        auto check_slice = [&](const std::string &needle, const char *field) -> bool {
            if (slice.find(needle) == std::string::npos) {
                return fail(std::string("char_id ") + std::to_string(cid) + " mismatch in " + field + ": expected " + needle);
            }
            return true;
        };

        if (!check_slice(std::string("\"name\": \"") + f.name + "\"", "name")) return false;
        if (!check_slice(std::string("\"overlay_id\": \"") + f.overlay_id + "\"", "overlay_id")) return false;
        if (!check_slice(std::string("\"cd_file_id_hex\": \"") + fid_buf + "\"", "cd_file_id_hex")) return false;
        if (!check_slice(std::string("\"overlay_sha256\": \"") + f.overlay_sha256_hex + "\"", "overlay_sha256")) return false;

        /* Verify all 16 part usable_rect_px entries match C++ layout verbatim. */
        for (uint32_t p = 0u; p < TK_ADMG_PART_COUNT; ++p) {
            TkAdmgChartRect r{};
            if (!tk_actor_damage_get_part_chart(cid, p, &r)) return false;
            char rect_buf[96];
            std::snprintf(rect_buf, sizeof(rect_buf), "\"usable_rect_px\": [%u, %u, %u, %u]",
                          r.px_x, r.px_y, r.px_w, r.px_h);
            if (!check_slice(rect_buf, "usable_rect_px")) return false;
        }
    }

    if (out_err && out_err_cap > 0u) out_err[0] = '\0';
    return true;
}

/* =========================================================================
 * Context Lifecycle, Blood Gate, Overlay Ownership & Reset
 * ========================================================================= */

TkAdmgContext *tk_actor_damage_create(void) {
    return new TkAdmgContext();
}

void tk_actor_damage_destroy(TkAdmgContext *ctx) {
    delete ctx;
}

void tk_actor_damage_set_blood_enabled(TkAdmgContext *ctx, bool enabled) {
    if (!ctx) return;
    if (!enabled) {
        ctx->blood_enabled = false;
        clear_all_damage_state(ctx);
        ctx->stats.blood_off_clears++;
    } else {
        ctx->blood_enabled = true;
    }
}

bool tk_actor_damage_is_blood_enabled(const TkAdmgContext *ctx) {
    return ctx ? ctx->blood_enabled : false;
}

void tk_actor_damage_on_camera_cut(TkAdmgContext *ctx, uint64_t new_cut_epoch) {
    if (!ctx) return;
    /* Camera cuts preserve 100% of physical stains, wound anchors, drips, and cut caps! */
    ctx->cut_epoch = (new_cut_epoch > ctx->cut_epoch) ? new_cut_epoch : (ctx->cut_epoch + 1u);
    ctx->stats.camera_cuts_preserved++;
}

void tk_actor_damage_reset_round(TkAdmgContext *ctx,
                                 uint64_t new_match_epoch,
                                 TkAdmgResetReason reason) {
    if (!ctx) return;
    ctx->match_epoch = (new_match_epoch > ctx->match_epoch) ? new_match_epoch : (ctx->match_epoch + 1u);
    clear_all_damage_state(ctx);
    if (reason == TK_ADMG_RESET_BLOOD_OFF) {
        ctx->stats.blood_off_clears++;
    } else {
        ctx->stats.round_resets++;
    }
}

bool tk_actor_damage_on_overlay_load(TkAdmgContext *ctx,
                                     const char *sha256_hex,
                                     uint32_t load_va,
                                     uint32_t byte_size,
                                     bool clear_on_practice,
                                     TkAdmgOverlayState *out_state) {
    if (!ctx || !sha256_hex || load_va != TK_ADMG_OVERLAY_BASE_VA) return false;
    if (byte_size == 0u || byte_size > TK_ADMG_OVERLAY_KAPE_MAX_BYTES) return false;

    bool is_practice = false;
    int32_t char_id = -1;
    uint32_t expected_bytes = 0u;

    if (hex_equals_ci(sha256_hex, TK_ADMG_PRACTICE_SHA256)) {
        is_practice = true;
        expected_bytes = TK_ADMG_PRACTICE_BYTES;
    } else {
        const TkAdmgFighterSpec *spec = tk_actor_damage_find_fighter_by_overlay_hash(sha256_hex);
        if (!spec) return false;
        char_id = static_cast<int32_t>(spec->char_id);
        expected_bytes = spec->overlay_bytes;
    }
    if (byte_size != expected_bytes) return false;

    const bool had_prev = ctx->overlay.loaded;
    const uint64_t prev_gen = ctx->overlay.overlay_gen;

    ctx->overlay.loaded = true;
    ctx->overlay.is_practice = is_practice;
    ctx->overlay.char_id = char_id;
    ctx->overlay.overlay_gen = prev_gen + 1u;
    ctx->overlay.load_va = load_va;
    ctx->overlay.byte_size = byte_size;
    ctx->overlay.end_va_exclusive = load_va + byte_size;
    std::snprintf(ctx->overlay.sha256_hex, sizeof(ctx->overlay.sha256_hex), "%s", sha256_hex);
    ctx->stats.overlay_swaps++;

    if (is_practice && clear_on_practice) {
        tk_actor_damage_reset_round(ctx, ctx->match_epoch + 1u, TK_ADMG_RESET_PRACTICE);
    } else if (had_prev) {
        /* Genuine ownership change at 0x800EEC90:
         *   1. Invalidate prior overlay-owned finisher attachments (detached limbs,
         *      active finisher cut caps, and overlay_owned wound anchors).
         *   2. PRESERVE 100% of surviving regular actor combat stains & maps! */
        uint64_t invalidated = 0u;
        uint64_t preserved_stains = 0u;

        /* Remove detached limbs belonging to the superseded overlay generation. */
        for (const auto &d : ctx->detached_limbs) {
            if (d.overlay_gen == prev_gen) invalidated++;
        }
        ctx->detached_limbs.erase(
            std::remove_if(ctx->detached_limbs.begin(), ctx->detached_limbs.end(),
                           [prev_gen](const TkAdmgDetachedLimb &d) {
                               return d.overlay_gen == prev_gen;
                           }),
            ctx->detached_limbs.end());

        for (uint32_t i = 0u; i < TK_ADMG_MAX_ACTIVE_FIGHTERS; ++i) {
            auto &s = ctx->slots[i];
            if (!s.occupied) continue;

            /* Remove overlay-owned wounds from prior overlay_gen; preserve regular combat wounds! */
            std::vector<TkAdmgWoundAnchor> kept;
            kept.reserve(s.wounds.size());
            for (auto &w : s.wounds) {
                if (w.overlay_owned && w.overlay_gen == prev_gen) {
                    invalidated++;
                    continue;
                }
                if (w.detached_limb_id != 0u) {
                    /* Detachment belonged to previous overlay -> invalidate detached link */
                    invalidated++;
                    continue;
                }
                kept.push_back(w);
                preserved_stains++;
            }
            s.wounds.swap(kept);

            /* Clear prior finisher cut-cap band ONLY (y in [960, 1024)), leaving all
             * 16 body-part stain sub-charts (y in [0, 960)) 100% intact! */
            if (s.masks.active_cut_cap_mask != 0u) {
                invalidated++;
                uint8_t *buf = ctx->slot_buffer(i);
                const size_t cap_band_ofs = static_cast<size_t>(TK_ADMG_CAP_BAND_Y_PX) *
                                            TK_ADMG_ATLAS_DIM * TK_ADMG_TEXEL_BYTES;
                const size_t cap_band_len = (TK_ADMG_ATLAS_DIM - TK_ADMG_CAP_BAND_Y_PX) *
                                            TK_ADMG_ATLAS_DIM * TK_ADMG_TEXEL_BYTES;
                std::memset(buf + cap_band_ofs, 0, cap_band_len);

                s.masks.active_cut_cap_mask = 0u;
                s.masks.blas_cut_cap_mask = 0u;
                s.masks.attached_part_mask = TK_ADMG_ALL_PARTS_MASK;
                s.masks.visible_geometry_mask = TK_ADMG_ALL_PARTS_MASK & ~s.masks.camera_hidden_mask;
                s.masks.blas_part_mask = TK_ADMG_ALL_PARTS_MASK;
                s.masks.shadow_cast_mask = TK_ADMG_ALL_PARTS_MASK;
                s.masks.ray_receive_mask = TK_ADMG_ALL_PARTS_MASK;
                for (uint32_t p = 0u; p < TK_ADMG_PART_COUNT; ++p) {
                    s.masks.part_ray_masks[p] = TK_ADMG_RAY_MASK_ALL_VISIBLE;
                }
                s.masks.topology_epoch++;
                s.masks.blas_generation++;
                s.masks.blas_rebuild_required = true;
            }
        }

        update_slot_detached_counts(ctx);
        ctx->stats.overlay_attachments_invalidated += invalidated;
        ctx->stats.surviving_stains_preserved_on_overlay_swap += preserved_stains;
        ctx->refresh_live_counters();
    }

    if (out_state) *out_state = ctx->overlay;
    return true;
}

/* =========================================================================
 * Deterministic 16 MiB (4x1024^2) UV Chart Allocator & Posed Bones
 * ========================================================================= */

TkAdmgAllocStatus tk_actor_damage_allocate_actor(TkAdmgContext *ctx,
                                                 uint32_t actor_slot,
                                                 uint32_t spawn_generation,
                                                 uint32_t char_id,
                                                 uint32_t costume_id,
                                                 uint32_t *out_chart_slot) {
    if (!ctx || char_id >= TK_ADMG_FIGHTER_COUNT || spawn_generation == 0u) {
        return TK_ADMG_ALLOC_INVALID_ARG;
    }

    const int existing = ctx->find_pool_slot(actor_slot);
    if (existing >= 0) {
        auto &s = ctx->slots[static_cast<size_t>(existing)];
        if (s.spawn_generation == spawn_generation && s.char_id == char_id) {
            /* Costume swap on same fighter lifetime: preserve 100% of stains & anchors! */
            s.costume_id = costume_id;
            if (out_chart_slot) *out_chart_slot = static_cast<uint32_t>(existing);
            return TK_ADMG_ALLOC_PRESERVED_COSTUME_SWAP;
        }
        /* New generation or fighter ID on existing slot: cleanly recycle its 4 MiB buffer. */
        clear_slot_atlas(ctx, static_cast<uint32_t>(existing));
        remove_detached_for_actor(ctx, actor_slot);
        s.costume_id = costume_id;
        s.reset_poses_and_masks(actor_slot, spawn_generation, char_id);
        ctx->refresh_live_counters();
        if (out_chart_slot) *out_chart_slot = static_cast<uint32_t>(existing);
        return TK_ADMG_ALLOC_RECYCLED_NEW_GENERATION;
    }

    /* Deterministic first-free search across the 4 fixed chart slots (16 MiB cap). */
    for (uint32_t i = 0u; i < TK_ADMG_MAX_ACTIVE_FIGHTERS; ++i) {
        if (!ctx->slots[i].occupied) {
            clear_slot_atlas(ctx, i);
            auto &s = ctx->slots[i];
            s.occupied = true;
            s.costume_id = costume_id;
            s.reset_poses_and_masks(actor_slot, spawn_generation, char_id);
            ctx->refresh_live_counters();
            if (out_chart_slot) *out_chart_slot = i;
            return TK_ADMG_ALLOC_OK;
        }
    }

    /* All 4 active slots (16 MiB) are occupied -> hard reject! */
    ctx->stats.budget_rejections++;
    return TK_ADMG_ALLOC_BUDGET_EXHAUSTED;
}

bool tk_actor_damage_release_actor(TkAdmgContext *ctx, uint32_t actor_slot) {
    if (!ctx) return false;
    const int idx = ctx->find_pool_slot(actor_slot);
    if (idx < 0) return false;
    const uint32_t ui = static_cast<uint32_t>(idx);
    clear_slot_atlas(ctx, ui);
    remove_detached_for_actor(ctx, actor_slot);
    ctx->slots[ui].wounds.clear();
    ctx->slots[ui].drips.clear();
    ctx->slots[ui].occupied = false;
    ctx->refresh_live_counters();
    return true;
}

bool tk_actor_damage_set_bone_pose(TkAdmgContext *ctx,
                                   uint32_t actor_slot,
                                   uint32_t spawn_generation,
                                   uint32_t part_id,
                                   const TkAdmgPose3D *world_pose) {
    if (!ctx || !world_pose || part_id >= TK_ADMG_PART_COUNT) return false;
    const int idx = ctx->find_pool_slot(actor_slot);
    if (idx < 0) return false;
    auto &s = ctx->slots[static_cast<size_t>(idx)];
    if (s.spawn_generation != spawn_generation) return false;
    sanitize_pose(*world_pose, s.bone_poses[part_id]);
    return true;
}

/* =========================================================================
 * Wound Stamping, Bone-Local Evaluation, Texel Sampling & Drip Advection
 * ========================================================================= */

bool tk_actor_damage_stamp_wound(TkAdmgContext *ctx,
                                 const TkAdmgWoundRequest *req,
                                 TkAdmgWoundAnchor *out_anchor) {
    if (!ctx || !req || !ctx->blood_enabled) return false;
    if (req->key.part_id >= TK_ADMG_PART_COUNT || req->key.char_id >= TK_ADMG_FIGHTER_COUNT) {
        return false;
    }

    const int idx = ctx->find_pool_slot(req->key.actor_slot);
    if (idx < 0) return false;
    const uint32_t pool_idx = static_cast<uint32_t>(idx);
    auto &s = ctx->slots[pool_idx];
    if (s.spawn_generation != req->key.spawn_generation || s.char_id != req->key.char_id) {
        return false;
    }

    /* Cannot stamp onto a limb that has already been severed off the actor. */
    if ((s.masks.attached_part_mask & (1u << req->key.part_id)) == 0u) {
        return false;
    }

    /* Validate and normalize barycentrics. */
    float b0 = req->key.barycentrics[0];
    float b1 = req->key.barycentrics[1];
    float b2 = req->key.barycentrics[2];
    if (!std::isfinite(b0) || !std::isfinite(b1) || !std::isfinite(b2)) return false;
    const float bsum = b0 + b1 + b2;
    if (bsum <= 1e-6f || b0 < -1e-3f || b1 < -1e-3f || b2 < -1e-3f) return false;
    b0 = clampf(b0 / bsum, 0.0f, 1.0f);
    b1 = clampf(b1 / bsum, 0.0f, 1.0f);
    b2 = clampf(1.0f - b0 - b1, 0.0f, 1.0f);

    Vec3 local_p{0.0f, 0.0f, 0.0f};
    Vec3 local_n{0.0f, 0.0f, 1.0f};
    Vec3 local_t{1.0f, 0.0f, 0.0f};

    if (req->has_rest_triangle) {
        const Vec3 v0 = load_v3(req->rest_tri.v0);
        const Vec3 v1 = load_v3(req->rest_tri.v1);
        const Vec3 v2 = load_v3(req->rest_tri.v2);
        local_p = v3_add(v3_add(v3_scale(v0, b0), v3_scale(v1, b1)), v3_scale(v2, b2));

        const Vec3 n0 = load_v3(req->rest_tri.n0);
        const Vec3 n1 = load_v3(req->rest_tri.n1);
        const Vec3 n2 = load_v3(req->rest_tri.n2);
        const Vec3 n_interp = v3_add(v3_add(v3_scale(n0, b0), v3_scale(n1, b1)), v3_scale(n2, b2));
        const Vec3 face_n = v3_cross(v3_sub(v1, v0), v3_sub(v2, v0));
        local_n = v3_norm(n_interp, v3_norm(face_n, {0.0f, 0.0f, 1.0f}));

        const Vec3 t0 = load_v3(req->rest_tri.t0);
        const Vec3 t1 = load_v3(req->rest_tri.t1);
        const Vec3 t2 = load_v3(req->rest_tri.t2);
        Vec3 t_interp = v3_add(v3_add(v3_scale(t0, b0), v3_scale(t1, b1)), v3_scale(t2, b2));
        if (v3_len(t_interp) < 1e-5f) {
            t_interp = v3_sub(v1, v0);
        }
        /* Gram-Schmidt orthonormalize tangent against local_n. */
        t_interp = v3_sub(t_interp, v3_scale(local_n, v3_dot(t_interp, local_n)));
        const Vec3 fallback_t = (std::fabs(local_n.y) < 0.9f)
            ? v3_cross({0.0f, 1.0f, 0.0f}, local_n)
            : v3_cross({1.0f, 0.0f, 0.0f}, local_n);
        local_t = v3_norm(t_interp, v3_norm(fallback_t, {1.0f, 0.0f, 0.0f}));
    } else {
        const TkAdmgPose3D &bone_pose = s.bone_poses[req->key.part_id];
        local_p = pose_inv_transform_point(bone_pose, load_v3(req->world_hit_pos));
        local_n = pose_inv_transform_normal(bone_pose, load_v3(req->world_hit_normal));
        const Vec3 ref_up = (std::fabs(local_n.y) < 0.9f) ? Vec3{0.0f, -1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
        local_t = v3_norm(v3_cross(ref_up, local_n), {1.0f, 0.0f, 0.0f});
    }

    TkAdmgChartRect rect{};
    if (!tk_actor_damage_get_part_chart(req->key.char_id, req->key.part_id, &rect)) return false;

    float local_uv[2] = {0.5f, 0.5f};
    project_bone_local_to_chart_uv(req->key.part_id, local_p, local_n, local_uv);

    float aux_uv[2] = {0.0f, 0.0f};
    local_uv_to_atlas_uv(rect, local_uv[0], local_uv[1], aux_uv);

    const float rad_uv = clampf(req->radius_uv > 0.0f ? req->radius_uv : 0.018f, 0.004f, 0.06f);
    const float pig = clampf(req->pigment, 0.0f, 1.0f);
    const float wet = clampf(req->wetness, 0.0f, 1.0f);
    const float dep = clampf(req->wound_depth, 0.0f, 1.0f);

    TkAdmgWoundAnchor anchor{};
    anchor.key = req->key;
    anchor.key.barycentrics[0] = b0;
    anchor.key.barycentrics[1] = b1;
    anchor.key.barycentrics[2] = b2;
    store_v3(local_p, anchor.bone_local_pos);
    store_v3(local_n, anchor.bone_local_normal);
    store_v3(local_t, anchor.bone_local_tangent);
    anchor.local_chart_uv[0] = local_uv[0];
    anchor.local_chart_uv[1] = local_uv[1];
    anchor.aux_uv[0] = aux_uv[0];
    anchor.aux_uv[1] = aux_uv[1];
    anchor.radius_uv = rad_uv;
    anchor.pigment = pig;
    anchor.wetness = wet;
    anchor.wound_depth = dep;
    anchor.age_sec = 0.0f;
    anchor.source_event_id = req->source_event_id;
    anchor.overlay_gen = req->overlay_owned ? ctx->overlay.overlay_gen : 0u;
    anchor.overlay_owned = req->overlay_owned;
    anchor.detached_limb_id = 0u;

    if (s.wounds.size() < TK_ADMG_MAX_WOUNDS_PER_ACTOR) {
        s.wounds.push_back(anchor);
    } else {
        s.wounds[ctx->stats.total_wounds_stamped % TK_ADMG_MAX_WOUNDS_PER_ACTOR] = anchor;
    }

    const float rad_px = rad_uv * static_cast<float>(TK_ADMG_ATLAS_DIM);
    paint_disk_in_rect(ctx->slot_buffer(pool_idx), rect, local_uv[0], local_uv[1],
                       rad_px, pig, wet, dep, 0.0f,
                       req->cosmetic_seed ^ (static_cast<uint64_t>(req->key.triangle_id) << 16u),
                       true, true);
    s.part_dirty[req->key.part_id] = true;

    /* Spawn an active drip runner if the impact deposited wet blood. */
    if (wet > 0.15f && pig > 0.10f) {
        ActiveDrip d{};
        d.part_id = req->key.part_id;
        d.u_local = local_uv[0];
        d.v_local = local_uv[1];
        d.bone_local_normal = local_n;
        d.pigment = pig;
        d.wetness = wet;
        d.age_sec = 0.0f;
        d.radius_px = clampf(rad_px * 0.28f, 1.8f, 5.5f);
        d.active = true;

        bool placed = false;
        for (auto &slot_d : s.drips) {
            if (!slot_d.active) {
                slot_d = d;
                placed = true;
                break;
            }
        }
        if (!placed) {
            if (s.drips.size() < TK_ADMG_MAX_ACTIVE_DRIPS_PER_ACTOR) {
                s.drips.push_back(d);
            } else {
                s.drips[0] = d;
            }
        }
    }

    ctx->stats.total_wounds_stamped++;
    ctx->refresh_live_counters();
    if (out_anchor) *out_anchor = anchor;
    return true;
}

bool tk_actor_damage_eval_wound_world(const TkAdmgContext *ctx,
                                      const TkAdmgWoundAnchor *anchor,
                                      float out_world_pos[3],
                                      float out_world_normal[3],
                                      float out_world_tangent[3]) {
    if (!ctx || !anchor || !out_world_pos || !out_world_normal) return false;
    if (anchor->key.part_id >= TK_ADMG_PART_COUNT) return false;

    const TkAdmgPose3D *pose = nullptr;
    if (anchor->detached_limb_id != 0u) {
        for (const auto &dl : ctx->detached_limbs) {
            if (dl.active && dl.detached_id == anchor->detached_limb_id) {
                pose = &dl.pose;
                break;
            }
        }
        if (!pose) return false;
    } else {
        const int idx = ctx->find_pool_slot(anchor->key.actor_slot);
        if (idx < 0) return false;
        const auto &s = ctx->slots[static_cast<size_t>(idx)];
        if (s.spawn_generation != anchor->key.spawn_generation) return false;
        if ((s.masks.attached_part_mask & (1u << anchor->key.part_id)) == 0u) return false;
        pose = &s.bone_poses[anchor->key.part_id];
    }

    const Vec3 wp = pose_transform_point(*pose, load_v3(anchor->bone_local_pos));
    const Vec3 wn = pose_transform_normal(*pose, load_v3(anchor->bone_local_normal));
    store_v3(wp, out_world_pos);
    store_v3(wn, out_world_normal);
    if (out_world_tangent) {
        const Vec3 wt = pose_transform_tangent(*pose, load_v3(anchor->bone_local_tangent));
        store_v3(wt, out_world_tangent);
    }
    return true;
}

size_t tk_actor_damage_get_actor_wounds(const TkAdmgContext *ctx,
                                        uint32_t actor_slot,
                                        TkAdmgWoundAnchor *out_wounds,
                                        size_t max_wounds) {
    if (!ctx) return 0u;
    const int idx = ctx->find_pool_slot(actor_slot);
    if (idx < 0) return 0u;
    const auto &w = ctx->slots[static_cast<size_t>(idx)].wounds;
    if (!out_wounds || max_wounds == 0u) return w.size();
    const size_t n = std::min(max_wounds, w.size());
    for (size_t i = 0u; i < n; ++i) out_wounds[i] = w[i];
    return n;
}

void tk_actor_damage_advect_drips(TkAdmgContext *ctx,
                                  float dt_sec,
                                  const float gravity_world[3]) {
    if (!ctx || !ctx->blood_enabled || !std::isfinite(dt_sec) || dt_sec <= 0.0f) return;

    const Vec3 g_world = gravity_world
        ? load_v3(gravity_world)
        : Vec3{0.0f, -9.81f, 0.0f};
    const float g_mag = std::max(v3_len(g_world), 1e-4f);

    const uint32_t steps = std::max<uint32_t>(1u, static_cast<uint32_t>(std::ceil(dt_sec / kMaxSubStepSec)));
    const float sub_dt = dt_sec / static_cast<float>(steps);
    const float sub_wet_decay = std::exp(-sub_dt / kWetDryTauSec);
    const float sub_pig_decay = std::exp(-sub_dt / kPigmentFadeTauSec);

    for (uint32_t pool_idx = 0u; pool_idx < TK_ADMG_MAX_ACTIVE_FIGHTERS; ++pool_idx) {
        auto &s = ctx->slots[pool_idx];
        if (!s.occupied) continue;
        uint8_t *rgba = ctx->slot_buffer(pool_idx);

        /* Advance wound anchor ages & wetness/pigment. */
        const float full_wet_decay = std::exp(-dt_sec / kWetDryTauSec);
        const float full_pig_decay = std::exp(-dt_sec / kPigmentFadeTauSec);
        for (auto &w : s.wounds) {
            w.age_sec += dt_sec;
            w.wetness *= full_wet_decay;
            w.pigment *= full_pig_decay;
        }

        /* Substepped posed gravity drip advection with limb-seam traversal. */
        for (uint32_t step = 0u; step < steps; ++step) {
            for (auto &d : s.drips) {
                if (!d.active) continue;
                if (d.part_id >= TK_ADMG_PART_COUNT ||
                    (s.masks.attached_part_mask & (1u << d.part_id)) == 0u) {
                    d.active = false;
                    continue;
                }

                const TkAdmgPose3D &pose = s.bone_poses[d.part_id];
                /* Transform world gravity into this limb's posed bone-local space. */
                const Vec3 g_local = quat_inv_rotate(pose.rotation_quat, g_world);

                /* Orthonormal surface tangent frame (T_u circumferential, T_v downward +v). */
                const Vec3 n_loc = v3_norm(d.bone_local_normal, {0.0f, 0.0f, 1.0f});
                Vec3 tv_raw = v3_sub({0.0f, -1.0f, 0.0f}, v3_scale(n_loc, v3_dot({0.0f, -1.0f, 0.0f}, n_loc)));
                const Vec3 t_v = v3_norm(tv_raw, {0.0f, 0.0f, -1.0f});
                const Vec3 t_u = v3_norm(v3_cross(t_v, n_loc), {1.0f, 0.0f, 0.0f});

                /* Project bone-local gravity onto limb surface tangent plane. */
                const Vec3 g_tan = v3_sub(g_local, v3_scale(n_loc, v3_dot(g_local, n_loc)));
                const float du_dir = v3_dot(g_tan, t_u) / g_mag;
                const float dv_dir = v3_dot(g_tan, t_v) / g_mag;

                const float move = kDripSpeedChartPerSec * d.wetness * sub_dt;
                d.u_local += du_dir * move;
                d.v_local += dv_dir * move;

                /* Check if drip crossed a limb sub-chart boundary edge -> follow drip graph! */
                bool crossed_edge = false;
                TkAdmgChartEdge exit_edge = TK_ADMG_EDGE_BOTTOM;
                float edge_t = 0.5f;

                if (d.v_local > 1.0f) {
                    crossed_edge = true;
                    exit_edge = TK_ADMG_EDGE_BOTTOM;
                    edge_t = clampf(d.u_local, 0.05f, 0.95f);
                } else if (d.v_local < 0.0f) {
                    crossed_edge = true;
                    exit_edge = TK_ADMG_EDGE_TOP;
                    edge_t = clampf(d.u_local, 0.05f, 0.95f);
                } else if (d.u_local < 0.0f) {
                    crossed_edge = true;
                    exit_edge = TK_ADMG_EDGE_LEFT;
                    edge_t = clampf(d.v_local, 0.05f, 0.95f);
                } else if (d.u_local > 1.0f) {
                    crossed_edge = true;
                    exit_edge = TK_ADMG_EDGE_RIGHT;
                    edge_t = clampf(d.v_local, 0.05f, 0.95f);
                }

                if (crossed_edge) {
                    const TkAdmgDripEdge *edge = find_drip_edge(d.part_id, exit_edge);
                    if (edge && (s.masks.attached_part_mask & (1u << edge->to_part)) != 0u) {
                        const float mapped_t = edge->flip_along_edge ? (1.0f - edge_t) : edge_t;
                        d.part_id = edge->to_part;
                        switch (edge->to_edge) {
                            case TK_ADMG_EDGE_TOP:
                                d.u_local = mapped_t;
                                d.v_local = 0.02f;
                                break;
                            case TK_ADMG_EDGE_BOTTOM:
                                d.u_local = mapped_t;
                                d.v_local = 0.98f;
                                break;
                            case TK_ADMG_EDGE_LEFT:
                                d.u_local = 0.02f;
                                d.v_local = mapped_t;
                                break;
                            case TK_ADMG_EDGE_RIGHT:
                                d.u_local = 0.98f;
                                d.v_local = mapped_t;
                                break;
                        }
                        d.wetness *= edge->transfer_scale;
                        d.pigment *= edge->transfer_scale;
                        ctx->stats.seam_crossings++;
                    } else {
                        /* Open boundary or severed target limb -> pin drip at border. */
                        d.u_local = clampf(d.u_local, 0.01f, 0.99f);
                        d.v_local = clampf(d.v_local, 0.01f, 0.99f);
                        d.active = false;
                    }
                }

                /* Write advected blood back into stable rest-pose chart coords (depth unchanged). */
                TkAdmgChartRect rect{};
                if (tk_actor_damage_get_part_chart(s.char_id, d.part_id, &rect)) {
                    const float age_norm = clampf(d.age_sec / kAgeFullSec, 0.0f, 1.0f);
                    paint_disk_in_rect(rgba, rect, d.u_local, d.v_local,
                                       d.radius_px, d.pigment, d.wetness, 0.0f, age_norm,
                                       0xD4190001ULL ^ static_cast<uint64_t>(step),
                                       false, false);
                    s.part_dirty[d.part_id] = true;
                }

                d.age_sec += sub_dt;
                d.wetness *= sub_wet_decay;
                d.pigment *= sub_pig_decay;
                d.radius_px = std::max(1.25f, d.radius_px * (1.0f - 0.04f * sub_dt));
                if (d.wetness < 0.04f) {
                    d.active = false;
                }
            }
        }

        /* Age & dry painted RGBA8 texels across dirty sub-charts (gloss dries before pigment). */
        s.dry_dt_accum += dt_sec;
        if (s.dry_dt_accum >= kMinDryFlushSec) {
            const float flush_dt = s.dry_dt_accum;
            s.dry_dt_accum = 0.0f;
            const float w_mul = std::exp(-flush_dt / kWetDryTauSec);
            const float p_mul = std::exp(-flush_dt / kPigmentFadeTauSec);
            const float a_add = flush_dt / kAgeFullSec;

            for (uint32_t p = 0u; p < TK_ADMG_PART_COUNT; ++p) {
                if (!s.part_dirty[p]) continue;
                TkAdmgChartRect r{};
                if (!tk_actor_damage_get_part_chart(s.char_id, p, &r)) continue;
                for (uint32_t y = r.px_y; y < r.px_y + r.px_h; ++y) {
                    uint8_t *row_ptr = rgba + (static_cast<size_t>(y) * TK_ADMG_ATLAS_DIM + r.px_x) * TK_ADMG_TEXEL_BYTES;
                    for (uint32_t x = 0u; x < r.px_w; ++x) {
                        uint8_t *px = row_ptr + static_cast<size_t>(x) * TK_ADMG_TEXEL_BYTES;
                        if ((px[0] | px[1] | px[2] | px[3]) == 0u) continue;
                        const float cur_p = static_cast<float>(px[0]) / 255.0f;
                        const float cur_w = static_cast<float>(px[1]) / 255.0f;
                        const float cur_a = static_cast<float>(px[3]) / 255.0f;
                        px[0] = to_u8(cur_p * p_mul);
                        px[1] = to_u8(cur_w * w_mul);
                        /* px[2] wound_depth stays pinned! */
                        px[3] = to_u8(cur_a + a_add);
                    }
                }
                dilate_rect_gutters(rgba, r);
            }
        }
    }

    ctx->refresh_live_counters();
}

bool tk_actor_damage_sample_texel(const TkAdmgContext *ctx,
                                  uint32_t actor_slot,
                                  float aux_u,
                                  float aux_v,
                                  TkAdmgTexel *out_texel) {
    if (!ctx || !out_texel) return false;
    const int idx = ctx->find_pool_slot(actor_slot);
    if (idx < 0) return false;
    const uint32_t x = std::min<uint32_t>(
        TK_ADMG_ATLAS_DIM - 1u,
        static_cast<uint32_t>(clampf(aux_u, 0.0f, 1.0f) * static_cast<float>(TK_ADMG_ATLAS_DIM)));
    const uint32_t y = std::min<uint32_t>(
        TK_ADMG_ATLAS_DIM - 1u,
        static_cast<uint32_t>(clampf(aux_v, 0.0f, 1.0f) * static_cast<float>(TK_ADMG_ATLAS_DIM)));

    const uint8_t *px = ctx->slot_buffer(static_cast<uint32_t>(idx)) +
                        (static_cast<size_t>(y) * TK_ADMG_ATLAS_DIM + x) * TK_ADMG_TEXEL_BYTES;
    out_texel->pigment = static_cast<float>(px[0]) / 255.0f;
    out_texel->wetness = static_cast<float>(px[1]) / 255.0f;
    out_texel->wound_depth = static_cast<float>(px[2]) / 255.0f;
    out_texel->age = static_cast<float>(px[3]) / 255.0f;
    return true;
}

bool tk_actor_damage_part_stats(const TkAdmgContext *ctx,
                                uint32_t actor_slot,
                                uint32_t part_id,
                                uint32_t *out_nonzero_px,
                                float *out_peak_pigment,
                                float *out_peak_wetness,
                                float *out_mean_age) {
    if (!ctx || part_id >= TK_ADMG_PART_COUNT) return false;
    const int idx = ctx->find_pool_slot(actor_slot);
    if (idx < 0) return false;
    const auto &s = ctx->slots[static_cast<size_t>(idx)];
    TkAdmgChartRect r{};
    if (!tk_actor_damage_get_part_chart(s.char_id, part_id, &r)) return false;

    const uint8_t *rgba = ctx->slot_buffer(static_cast<uint32_t>(idx));
    uint32_t nz = 0u;
    float peak_p = 0.0f;
    float peak_w = 0.0f;
    double age_sum = 0.0;

    for (uint32_t y = r.px_y; y < r.px_y + r.px_h; ++y) {
        const uint8_t *row_ptr = rgba + (static_cast<size_t>(y) * TK_ADMG_ATLAS_DIM + r.px_x) * TK_ADMG_TEXEL_BYTES;
        for (uint32_t x = 0u; x < r.px_w; ++x) {
            const uint8_t *px = row_ptr + static_cast<size_t>(x) * TK_ADMG_TEXEL_BYTES;
            if ((px[0] | px[1] | px[2] | px[3]) == 0u) continue;
            nz++;
            const float p = static_cast<float>(px[0]) / 255.0f;
            const float w = static_cast<float>(px[1]) / 255.0f;
            const float a = static_cast<float>(px[3]) / 255.0f;
            if (p > peak_p) peak_p = p;
            if (w > peak_w) peak_w = w;
            age_sum += static_cast<double>(a);
        }
    }

    if (out_nonzero_px) *out_nonzero_px = nz;
    if (out_peak_pigment) *out_peak_pigment = peak_p;
    if (out_peak_wetness) *out_peak_wetness = peak_w;
    if (out_mean_age) *out_mean_age = (nz > 0u) ? static_cast<float>(age_sum / static_cast<double>(nz)) : 0.0f;
    return true;
}

const uint8_t *tk_actor_damage_get_atlas_rgba8(const TkAdmgContext *ctx,
                                               uint32_t actor_slot,
                                               uint32_t *out_width,
                                               uint32_t *out_height) {
    if (!ctx) return nullptr;
    const int idx = ctx->find_pool_slot(actor_slot);
    if (idx < 0) return nullptr;
    if (out_width) *out_width = TK_ADMG_ATLAS_DIM;
    if (out_height) *out_height = TK_ADMG_ATLAS_DIM;
    return ctx->slot_buffer(static_cast<uint32_t>(idx));
}

/* =========================================================================
 * Camera-Hide Guard & Atomic Confirmed Finisher Sever / Cut-Cap Evaluation
 * ========================================================================= */

bool tk_actor_damage_report_camera_limb_hide(TkAdmgContext *ctx,
                                             uint32_t actor_slot,
                                             uint32_t spawn_generation,
                                             uint32_t part_id,
                                             bool camera_hidden) {
    if (!ctx || part_id >= TK_ADMG_PART_COUNT) return false;
    const int idx = ctx->find_pool_slot(actor_slot);
    if (idx < 0) return false;
    auto &s = ctx->slots[static_cast<size_t>(idx)];
    if (s.spawn_generation != spawn_generation) return false;

    /* HARD INVARIANT (remaster.md M9.3.2):
     * Temporary camera-facing limb hiding NEVER severs a limb, NEVER activates
     * a cut cap, NEVER removes damage anchors, NEVER alters BLAS/shadow masks,
     * and NEVER spawns a detached limb! */
    const uint32_t bit = 1u << part_id;
    if (camera_hidden) {
        s.masks.camera_hidden_mask |= bit;
    } else {
        s.masks.camera_hidden_mask &= ~bit;
    }
    s.masks.visible_geometry_mask = s.masks.attached_part_mask & ~s.masks.camera_hidden_mask;
    return true;
}

TkAdmgSeverStatus tk_actor_damage_apply_confirmed_sever(TkAdmgContext *ctx,
                                                        const TkAdmgSeverRequest *req,
                                                        TkAdmgDetachedLimb *out_detached) {
    if (!ctx || !req) return TK_ADMG_SEVER_REJECT_INVALID_ARG;
    if (!ctx->blood_enabled) return TK_ADMG_SEVER_REJECT_BLOOD_OFF;

    /* Explicitly reject any attempt to trigger severing from camera occlusion! */
    if (req->hide_reason == TK_ADMG_HIDE_CAMERA_OCCLUSION) {
        ctx->stats.camera_hide_sever_rejections++;
        return TK_ADMG_SEVER_REJECT_CAMERA_HIDE;
    }
    if (!req->confirmed_finisher_event || req->hide_reason != TK_ADMG_HIDE_CONFIRMED_FINISHER_SEVER) {
        return TK_ADMG_SEVER_REJECT_UNCONFIRMED;
    }

    /* Validate active kill overlay ownership at 0x800EEC90. */
    if (ctx->overlay.loaded && ctx->overlay.is_practice) {
        return TK_ADMG_SEVER_REJECT_PRACTICE_ACTIVE;
    }
    if (!ctx->overlay.loaded ||
        ctx->overlay.overlay_gen != req->overlay_gen ||
        !hex_equals_ci(ctx->overlay.sha256_hex, req->overlay_sha256_hex) ||
        ctx->overlay.char_id < 0 ||
        static_cast<uint32_t>(ctx->overlay.char_id) != req->killer_char_id) {
        return TK_ADMG_SEVER_REJECT_OVERLAY_MISMATCH;
    }

    if (req->cap_id >= TK_ADMG_CUT_CAP_COUNT) return TK_ADMG_SEVER_REJECT_INVALID_ARG;
    const int idx = ctx->find_pool_slot(req->victim_actor_slot);
    if (idx < 0) return TK_ADMG_SEVER_REJECT_INVALID_ARG;
    const uint32_t pool_idx = static_cast<uint32_t>(idx);
    auto &s = ctx->slots[pool_idx];
    if (s.spawn_generation != req->victim_spawn_generation) {
        return TK_ADMG_SEVER_REJECT_INVALID_ARG;
    }

    TkAdmgCutCapDef cap{};
    if (!tk_actor_damage_get_cut_cap_def(s.char_id, req->cap_id, &cap)) {
        return TK_ADMG_SEVER_REJECT_INVALID_ARG;
    }

    /* Prevent double-severing or duplicating an already-detached limb. */
    const uint32_t cap_bit = 1u << req->cap_id;
    const uint32_t root_bit = 1u << cap.detached_root_part_id;
    if ((s.masks.active_cut_cap_mask & cap_bit) != 0u ||
        (s.masks.attached_part_mask & root_bit) == 0u) {
        return TK_ADMG_SEVER_REJECT_ALREADY_SEVERED;
    }

    /* Restrict detached mask to parts currently still attached to this actor. */
    const uint32_t effective_detached_mask = cap.detached_part_mask & s.masks.attached_part_mask;
    if (effective_detached_mask == 0u) {
        return TK_ADMG_SEVER_REJECT_ALREADY_SEVERED;
    }

    /* =====================================================================
     * ATOMIC TRANSITION COMMIT:
     *   1. Visible limb geometry mask (clears severed parts from victim)
     *   2. Rest-pose boundary-ring cut-caps (both stump & detached sides)
     *   3. Damage anchor bindings (transfers anchors on severed parts)
     *   4. BLAS / shadow / ray-receive masks & topology/BLAS epoch bump
     * ===================================================================== */

    /* 1. Geometry masks: detached parts vanish from victim -> zero duplication! */
    s.masks.attached_part_mask &= ~effective_detached_mask;
    s.masks.visible_geometry_mask = s.masks.attached_part_mask & ~s.masks.camera_hidden_mask;

    /* 2. Cut-cap activation + detached limb creation (zero hollow uncapped mesh!). */
    s.masks.active_cut_cap_mask |= cap_bit;

    TkAdmgDetachedLimb dl{};
    dl.detached_id = ctx->next_detached_id++;
    dl.source_actor_slot = s.actor_slot;
    dl.source_spawn_generation = s.spawn_generation;
    dl.source_char_id = s.char_id;
    dl.cap_id = req->cap_id;
    dl.root_part_id = cap.detached_root_part_id;
    dl.part_mask = effective_detached_mask;
    dl.overlay_gen = req->overlay_gen;
    if (is_pose_zero_quat(req->detached_initial_pose)) {
        dl.pose = s.bone_poses[cap.detached_root_part_id];
    } else {
        sanitize_pose(req->detached_initial_pose, dl.pose);
    }
    for (int i = 0; i < 3; ++i) {
        dl.linear_vel[i] = req->detached_linear_vel[i];
        dl.angular_vel[i] = req->detached_angular_vel[i];
    }
    dl.has_matching_cap = true;
    dl.transferred_wound_count = 0u;
    dl.blas_ray_mask = TK_ADMG_RAY_MASK_ALL_VISIBLE;
    dl.active = true;

    /* Stamp fresh arterial flesh interior into the non-overlapping cut-cap UV disc. */
    paint_disk_in_rect(ctx->slot_buffer(pool_idx), cap.cap_uv_rect, 0.5f, 0.5f,
                       static_cast<float>(cap.cap_uv_rect.px_w) * 0.45f,
                       0.98f, 1.0f, 0.96f, 0.0f,
                       req->finisher_beat_hash ^ (static_cast<uint64_t>(req->cap_id) << 32u),
                       false, true);

    /* 3. Damage anchor binding transfer & active-drip termination on severed parts. */
    for (auto &w : s.wounds) {
        if (w.detached_limb_id == 0u &&
            ((1u << w.key.part_id) & effective_detached_mask) != 0u) {
            w.detached_limb_id = dl.detached_id;
            dl.transferred_wound_count++;
        }
    }
    for (auto &d : s.drips) {
        if (d.active && ((1u << d.part_id) & effective_detached_mask) != 0u) {
            d.active = false;
        }
    }

    if (ctx->detached_limbs.size() < TK_ADMG_MAX_DETACHED_LIMBS) {
        ctx->detached_limbs.push_back(dl);
    } else {
        ctx->detached_limbs[0] = dl;
    }

    /* 4. BLAS / shadow / ray masks switch atomically with geometry & caps. */
    s.masks.blas_part_mask = s.masks.attached_part_mask;
    s.masks.blas_cut_cap_mask = s.masks.active_cut_cap_mask;
    s.masks.shadow_cast_mask = s.masks.attached_part_mask;
    s.masks.ray_receive_mask = s.masks.attached_part_mask;
    for (uint32_t p = 0u; p < TK_ADMG_PART_COUNT; ++p) {
        if ((effective_detached_mask & (1u << p)) != 0u) {
            s.masks.part_ray_masks[p] = TK_ADMG_RAY_MASK_NONE;
        }
    }
    s.masks.topology_epoch++;
    s.masks.blas_generation++;
    s.masks.blas_rebuild_required = true;

    update_slot_detached_counts(ctx);
    ctx->stats.confirmed_severs_applied++;
    ctx->refresh_live_counters();

    if (out_detached) *out_detached = dl;
    return TK_ADMG_SEVER_APPLIED;
}

bool tk_actor_damage_update_detached_pose(TkAdmgContext *ctx,
                                          uint32_t detached_id,
                                          const TkAdmgPose3D *world_pose) {
    if (!ctx || !world_pose || detached_id == 0u) return false;
    for (auto &dl : ctx->detached_limbs) {
        if (dl.active && dl.detached_id == detached_id) {
            sanitize_pose(*world_pose, dl.pose);
            return true;
        }
    }
    return false;
}

bool tk_actor_damage_get_actor_masks(const TkAdmgContext *ctx,
                                     uint32_t actor_slot,
                                     TkAdmgActorMasks *out_masks) {
    if (!ctx || !out_masks) return false;
    const int idx = ctx->find_pool_slot(actor_slot);
    if (idx < 0) return false;
    *out_masks = ctx->slots[static_cast<size_t>(idx)].masks;
    return true;
}

bool tk_actor_damage_acknowledge_blas_rebuild(TkAdmgContext *ctx,
                                              uint32_t actor_slot) {
    if (!ctx) return false;
    const int idx = ctx->find_pool_slot(actor_slot);
    if (idx < 0) return false;
    ctx->slots[static_cast<size_t>(idx)].masks.blas_rebuild_required = false;
    return true;
}

size_t tk_actor_damage_get_detached_limbs(const TkAdmgContext *ctx,
                                          TkAdmgDetachedLimb *out_limbs,
                                          size_t max_limbs) {
    if (!ctx) return 0u;
    if (!out_limbs || max_limbs == 0u) return ctx->detached_limbs.size();
    const size_t n = std::min(max_limbs, ctx->detached_limbs.size());
    for (size_t i = 0u; i < n; ++i) out_limbs[i] = ctx->detached_limbs[i];
    return n;
}

bool tk_actor_damage_eval_cut_cap_world_ring(const TkAdmgContext *ctx,
                                             uint32_t actor_slot,
                                             uint32_t cap_id,
                                             uint32_t detached_id,
                                             TkAdmgRingEval *out_eval) {
    if (!ctx || !out_eval || cap_id >= TK_ADMG_CUT_CAP_COUNT) return false;
    const int idx = ctx->find_pool_slot(actor_slot);
    if (idx < 0) return false;
    const auto &s = ctx->slots[static_cast<size_t>(idx)];
    if ((s.masks.active_cut_cap_mask & (1u << cap_id)) == 0u) return false;

    TkAdmgCutCapDef cap{};
    if (!tk_actor_damage_get_cut_cap_def(s.char_id, cap_id, &cap)) return false;

    const TkAdmgPose3D &stump_pose = s.bone_poses[cap.stump_part_id];
    const TkAdmgPose3D *det_pose = nullptr;
    for (const auto &dl : ctx->detached_limbs) {
        if (dl.active && dl.source_actor_slot == actor_slot && dl.cap_id == cap_id &&
            (detached_id == 0u || dl.detached_id == detached_id)) {
            det_pose = &dl.pose;
            break;
        }
    }
    if (!det_pose) return false;

    const Vec3 center = load_v3(cap.rest_center);
    const Vec3 n_stump = v3_norm(load_v3(cap.stump_normal), {0.0f, 1.0f, 0.0f});
    const Vec3 t_a = v3_norm(load_v3(cap.tangent), {1.0f, 0.0f, 0.0f});
    const Vec3 t_b = v3_norm(v3_cross(n_stump, t_a), {0.0f, 0.0f, 1.0f});

    const uint32_t nverts = std::min<uint32_t>(cap.ring_vertex_count, TK_ADMG_MAX_RING_VERTS);
    out_eval->vertex_count = nverts;

    float max_gap = 0.0f;
    for (uint32_t i = 0u; i < nverts; ++i) {
        const float ang = kTwoPi * (static_cast<float>(i) / static_cast<float>(nverts));
        const Vec3 offset = v3_add(v3_scale(t_a, cap.radius_a * std::cos(ang)),
                                   v3_scale(t_b, cap.radius_b * std::sin(ang)));
        const Vec3 rest_pt = v3_add(center, offset);

        /* Pre-fitted rest-pose boundary ring skinned by stump & detached transforms! */
        const Vec3 ws = pose_transform_point(stump_pose, rest_pt);
        const Vec3 wd = pose_transform_point(*det_pose, rest_pt);
        store_v3(ws, out_eval->stump_ring_world[i]);
        store_v3(wd, out_eval->detached_ring_world[i]);
        const float gap = v3_len(v3_sub(ws, wd));
        if (gap > max_gap) max_gap = gap;
    }

    store_v3(pose_transform_normal(stump_pose, n_stump), out_eval->stump_normal_world);
    store_v3(pose_transform_normal(*det_pose, load_v3(cap.detached_normal)), out_eval->detached_normal_world);
    out_eval->max_seam_gap_m = max_gap;
    return true;
}

void tk_actor_damage_get_stats(const TkAdmgContext *ctx,
                               TkAdmgBudgetStats *out_stats) {
    if (!ctx || !out_stats) return;
    *out_stats = ctx->stats;
}
