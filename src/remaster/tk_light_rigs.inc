/* Light rigs, one per arena, in world metres (Y up, floor at 0, ring +-3.4).
 * Lamps sit on what the arena shows: torches, the furnace door, the caged
 * bulb, the sign over the alley door. Flames come first: the air pass draws
 * fire for the first `Flicker::Flame` lights of a rig. Included by
 * tk_light_scene.cpp inside its namespace. */

constexpr V3 kDown{0, -1, 0};
constexpr float kAll = -2;                          /* outer cosine: shines all around */

/* 4 Slaughterhouse of Flesh: cold work lights, one tired caged bulb, a red
 * warning lamp up on the gantry, and frosty vapour along the foot of the walls in
 * the far corner. */
const Light k_flesh[] = {
    {{-1.4f, 2.42f, -3.12f}, .07f, {1.f, .70f, .36f}, 2.0f, kDown, kAll, 0, 5.6f, .8f, Flicker::Tube},
    {{-.3f, 4.6f, .40f}, .07f, {.56f, .80f, 1.f}, 31.f, {.10f, -.99f, -.06f}, .64f, .95f, 9, .03f, Flicker::Steady},      /* the work light over the ring: next to no haze, or it veils the fighters */
    {{1.9f, 4.7f, -1.1f}, .10f, {.56f, .79f, 1.f}, 6.f, {.07f, -.99f, .08f}, .60f, .92f, 9.5f, .02f, Flicker::Dying},      /* its dying neighbour: just enough to read the hazard sign */
    {{3.95f, 3.0f, -1.2f}, .10f, {1.f, .05f, .02f}, 5.5f, {-.30f, .30f, -.90f}, .45f, .85f, 5.2f, 0.f, Flicker::Pulse},      /* turned up at the door wall: all round it made lava of the wet walkway behind the bars; no haze, or it glows in the black */
    {{2.8f, 4.4f, -2.85f}, .05f, {.58f, .82f, 1.f}, 20.f, {-.02f, -.975f, .22f}, .90f, .985f, 9, .50f, Flicker::Steady},      /* the one shaft in the haze: slim and upright in the far corner, off the vent, the hazard stripes and most windows. No cold light from behind the bars: blood turns milky */
    {{2.5f, .20f, -2.6f}, 1.5f, {.58f, .82f, 1.f}, .35f, kDown, kAll, 0, 4.4f, 30.f, Flicker::Steady},      /* next to no light and much haze: it shows the vapour that lay white at the foot of the walls in 1998 */
    {{2.6f, 4.4f, -3.0f}, .07f, {.58f, .82f, 1.f}, 16.f, {-.075f, -.666f, .742f}, .90f, .985f, 9, 0.f, Flicker::Steady},      /* from behind, over the right-hand floor, without haze: it makes blood and steel there shine wet, or they are the darkest of the floor */
};
/* 5 Chamber of Anguish: eight torches and nothing else but a breath of night. */
#define TORCH(x, z) {{x, 1.98f, z}, .12f, {1.f, .44f, .13f}, 3.4f, kDown, kAll, 0, 5.4f, .9f, Flicker::Flame}
const Light k_anguish[] = {
    /* the flames. Every second one throws twice the light: a key and a fill from wherever one looks. The lamp hangs .42 m over the flame's foot,
     * and the foot stands inside the basket (1.42 to 1.62 m), so that it glows through the bars as in 1998. Tilted up, because the basket keeps the
     * light from what lies below: bodies stand in it, the floor along the walls and the walls' feet stay black. No deeper orange: it makes one
     * colour of four fighters. No longer reach: they would rake the far walls and bring out one mirrored pattern of cracks */
    {{-3.3f, 1.84f, -1.4f}, .12f, {1.f, .63f, .35f}, 14.8f, {.825f, .4f, .4f}, .43f, .95f, 6.8f, .06f, Flicker::Flame},
    {{-1.5f, 1.84f, -3.29f}, .12f, {1.f, .63f, .35f}, 7.9f, {.4f, .4f, .825f}, .43f, .95f, 6.8f, .06f, Flicker::Flame},
    {{1.49f, 1.84f, -3.29f}, .12f, {1.f, .63f, .35f}, 15.2f, {-.4f, .4f, .825f}, .43f, .95f, 6.8f, .06f, Flicker::Flame},
    {{3.27f, 1.84f, -1.4f}, .12f, {1.f, .63f, .35f}, 8.5f, {-.825f, .4f, .4f}, .43f, .95f, 6.8f, .06f, Flicker::Flame},
    {{3.27f, 1.84f, 1.38f}, .12f, {1.f, .63f, .35f}, 14.8f, {-.825f, .4f, -.4f}, .43f, .95f, 6.8f, .06f, Flicker::Flame},
    {{1.49f, 1.84f, 3.27f}, .12f, {1.f, .63f, .35f}, 7.9f, {-.4f, .4f, -.825f}, .43f, .95f, 6.8f, .06f, Flicker::Flame},
    {{-1.5f, 1.84f, 3.27f}, .12f, {1.f, .63f, .35f}, 15.2f, {.4f, .4f, -.825f}, .43f, .95f, 6.8f, .06f, Flicker::Flame},
    {{-3.3f, 1.84f, 1.38f}, .12f, {1.f, .63f, .35f}, 8.5f, {.825f, .4f, -.4f}, .43f, .95f, 6.8f, .06f, Flicker::Flame},
    /* the pale pool in the middle of the floor, as in 1998; not blue, or blood turns brown. Keep it here: what comes after it is no fire of its own */
    {{.4f, 6.5f, .3f}, .3f, {.72f, .69f, .61f}, 16.f, kDown, .925f, .985f, 13, .3f, Flicker::Steady},
    /* the glow round every torch on its own wall, nearly white as in 1998: orange stone beside a flame turns to mustard. Short, so that the wall
     * is dark halfway to the next one; wide, so that the bars of the basket catch it */
    {{-2.75f, 2.3f, -1.18f}, .14f, {1.f, .63f, .39f}, 1.55f, {-.999f, -.05f, 0}, -.35f, 1.2f, 1.6f, 0, Flicker::Flame},
    {{-1.28f, 2.3f, -2.74f}, .14f, {1.f, .63f, .39f}, 1.08f, {0, -.05f, -.999f}, -.35f, 1.2f, 1.6f, 0, Flicker::Flame},
    {{1.27f, 2.3f, -2.74f}, .14f, {1.f, .63f, .39f}, 1.6f, {0, -.05f, -.999f}, -.35f, 1.2f, 1.6f, 0, Flicker::Flame},
    {{2.72f, 2.3f, -1.18f}, .14f, {1.f, .63f, .39f}, 1.15f, {.999f, -.05f, 0}, -.35f, 1.2f, 1.6f, 0, Flicker::Flame},
    {{2.72f, 2.3f, 1.16f}, .14f, {1.f, .63f, .39f}, 1.55f, {.999f, -.05f, 0}, -.35f, 1.2f, 1.6f, 0, Flicker::Flame},
    {{1.27f, 2.3f, 2.72f}, .14f, {1.f, .63f, .39f}, 1.08f, {0, -.05f, .999f}, -.35f, 1.2f, 1.6f, 0, Flicker::Flame},
    {{-1.28f, 2.3f, 2.72f}, .14f, {1.f, .63f, .39f}, 1.6f, {0, -.05f, .999f}, -.35f, 1.2f, 1.6f, 0, Flicker::Flame},
    {{-2.75f, 2.3f, 1.16f}, .14f, {1.f, .63f, .39f}, 1.15f, {-.999f, -.05f, 0}, -.35f, 1.2f, 1.6f, 0, Flicker::Flame},
};
/* 6 Crematorium: the furnace is the key; one cold morgue lamp hangs dead over the other end of the room. */
const Light k_crematorium[] = {
    {{2.90f, 1.30f, -.02f}, .30f, {1.f, .42f, .12f}, 25.f, {-1.f, -.02f, 0.f}, 0.f, 1.f, 6.4f, 0.f, Flicker::Pulse},     /* what the grate throws into the room: straight out, little of it at the drawers, nothing on its own wall */
    {{2.72f, 1.0f, -.02f}, .32f, {1.f, .40f, .10f}, 11.f, kDown, kAll, 0, 3.2f, .8f, Flicker::Pulse},                     /* the heat round the door, gone before the wall ends */
    {{-1.05f, 4.1f, 0.f}, .10f, {.38f, .72f, 1.f}, 4.f, {0.f, -1.f, 0.f}, .872f, .985f, 10, 1.0f, Flicker::Steady},
    {{-2.6f, 5.2f, 0.f}, .22f, {.36f, .68f, 1.f}, 21.f, {-.10f, -.995f, 0.f}, .47f, .80f, 9.0f, 0.f, Flicker::Steady},    /* high over the dead end: slate on the drawers and the pictures, cold backs against the fire; it must not reach the furnace wall */
};
/* 8 Lavatory: one tube burns over the ring, one stutters before the corner, one washes the urinals in green, one dies
 * over the sinks. What falls on blood and fighters stays nearly white: under a green lamp blood turns brown. The walls
 * have their green from the lamp that lights little else. The paint is lifted to .14 only: at .20 the plaster was as
 * pale as the porcelain. Little haze: it stood as a green pillar in the corner. */
const Light k_lavatory[] = {
    {{-.32f, 4.8f, .45f}, .16f, {1.f, 1.f, .90f}, 9.5f, {.19f, -.970f, -.05f}, .795f, .985f, 11.f, .5f, Flicker::Steady},
    {{2.55f, 3.8f, -1.15f}, .10f, {.66f, 1.f, .76f}, 13.0f, {-.42f, -.79f, .44f}, .64f, .95f, 8.4f, .15f, Flicker::Tube},      /* no steeper than .8 down: beyond that k_air_cs gives a lamp a thick shaft whatever its haze says, and it stood in the corner */
    {{-.10f, 3.75f, .0f}, .12f, {.60f, 1.f, .66f}, 26.0f, {.729f, -.683f, .0f}, .88f, .99f, 7.5f, .0f, Flicker::Steady},      /* from the ring onto the urinals: a lamp over them left the bowls black */
    {{-.25f, 3.75f, -.70f}, .12f, {.80f, 1.f, .74f}, 12.f, {.04f, -.75f, -.66f}, .72f, .985f, 6.4f, .0f, Flicker::Dying},      /* mirror, sinks, writing */
    {{-.9f, 4.4f, -.8f}, .12f, {1.f, 1.f, .90f}, 85.f, {-.59f, -.807f, .0f}, .72f, .97f, 4.95f, .0f, Flicker::Steady},      /* the stall doors, behind the camera in a fight and seen in the kill moves. Its range ends above the floor: in front of them the set dies away */
    {{-.75f, 4.4f, 3.35f}, .12f, {1.f, 1.f, .92f}, 28.f, {.646f, -.683f, -.341f}, .90f, .99f, 5.9f, .0f, Flicker::Steady},      /* whoever fights at the front edge, from the camera's side. It hardly reaches the floor, which dies away there */
};
/* 9 Asylum: one merciless bulb over white padding. */
const Light k_asylum[] = {
    {{.1f, 3.65f, -.1f}, .04f, {1.f, .97f, .91f}, 60.f, kDown, .18f, .56f, 6.4f, .03f, Flicker::Tube},      /* small and low under a shade: along the walls it falls off as the light painted on them in 1998 does; the corners and the ends stay dark by that paint */
    {{.1f, 3.65f, -.1f}, .04f, {1.f, .97f, .91f}, 6.f, {0, 1, 0}, -.60f, .10f, 4.f, 0.f, Flicker::Steady},      /* the same bulb, what leaks out over its shade: for whoever is thrown up there */
};
/* 10 Sewer: the canal glows through the bars and throws them on the floor: three steep cones from one point, so that
 * every bar has one shadow, and steady, because each lamp pulses in a time of its own. They end two metres into the
 * ring, short of where the cameras would see them mirrored in the blood, and below the chest. Street light falls
 * through a grate: a dirty pool in the middle, and two thin shafts down the wall with the drains, clear of the tunnel's
 * black end as the gate camera sees it. A wash each for the drains, the wall across and, dim, the arch: stone that
 * could be read in 1998. The rest is left to the dark, as it was then. */
const Light k_sewer[] = {
    {{-.2f, 2.3f, -4.9f}, .10f, {.42f, 1.f, .22f}, 14.f, {0, -.788f, .616f}, .927f, .982f, 6.6f, .02f, Flicker::Steady},
    {{-.2f, 2.3f, -4.9f}, .10f, {.42f, 1.f, .22f}, 17.f, {-.465f, -.743f, .481f}, .927f, .982f, 6.6f, .02f, Flicker::Steady},
    {{-.2f, 2.3f, -4.9f}, .10f, {.42f, 1.f, .22f}, 17.f, {.465f, -.743f, .481f}, .927f, .982f, 6.6f, .02f, Flicker::Steady},
    {{.2f, .30f, -6.6f}, 1.55f, {.42f, 1.f, .22f}, 20.f, kDown, kAll, 0, 6.2f, .14f, Flicker::Pulse},      /* as wide as the water: a smaller one stood as a burnt white spot in the wet sill at the bars' foot */
    {{2.2f, 7.6f, 1.6f}, .16f, {1.f, .82f, .48f}, 57.f, {-.283f, -.936f, -.209f}, .930f, .9963f, 22, 0, Flicker::Steady},
    {{3.45f, 7.6f, 2.35f}, .07f, {1.f, .82f, .48f}, 50.f, {-.080f, -.963f, -.257f}, .9962f, .9990f, 22, 4.5f, Flicker::Steady},
    {{3.55f, 7.6f, 1.45f}, .07f, {1.f, .82f, .48f}, 42.f, {-.080f, -.963f, -.257f}, .9975f, .9993f, 22, 4.5f, Flicker::Steady},
    {{-.4f, 3.7f, .1f}, .20f, {1.f, .84f, .54f}, 6.f, {.8245f, -.564f, -.0434f}, .89f, .985f, 12, 0, Flicker::Steady},
    {{.4f, 6.2f, .7f}, .30f, {.96f, .93f, .84f}, 11.f, kDown, .62f, .90f, 14, 0, Flicker::Steady},
    {{.6f, 5.4f, 2.6f}, .20f, {1.f, .84f, .56f}, 5.5f, {-.090f, -.485f, -.870f}, .92f, .975f, 14, 0, Flicker::Steady},
    {{1.4f, 5.2f, 2.0f}, .20f, {1.f, .84f, .54f}, 10.5f, {-.724f, -.570f, -.390f}, .90f, .975f, 14, 0, Flicker::Steady},
};
/* 11 Cell: the moon through the bars from the right, one weak bulb. The moon runs out at the front of the floor, where the set of 1998 ends in the dark. */
const Light k_cell[] = {
    {{.7f, 3.35f, -4.85f}, .055f, {.19f, .50f, 1.f}, 50.f, {-.28f, -.62f, .73f}, .38f, .86f, 10.5f, 1.12f, Flicker::Steady},
    {{-2.2f, 3.2f, -4.7f}, .055f, {.19f, .50f, 1.f}, 19.f, {.14f, -.62f, .77f}, .30f, .84f, 10.f, 1.f, Flicker::Steady},
    {{1.0f, 4.0f, 1.0f}, .07f, {1.f, .54f, .20f}, 19.f, {-.14f, -.98f, -.14f}, .78f, .97f, 10, 1.f, Flicker::Dying},
    {{.9f, 3.3f, 1.0f}, .12f, {1.f, .79f, .54f}, 11.f, {-.634f, -.417f, -.652f}, .89f, .985f, 8.5f, 0.f, Flicker::Steady},      /* what the bulb leaves on the far corner: the poster, the basin and the brick would drown there */
    {{.7f, 3.5f, .1f}, .12f, {1.f, .84f, .66f}, 5.f, {.777f, -.620f, -.106f}, .90f, .985f, 7.f, 0.f, Flicker::Steady},      /* and on the big photograph: between two shafts of the moon it hung unseen */
};
/* 12 Homicide: the red door sign throws its glow on the bricks above the door, as on the console, and a small red pool on the
 * doorstep; the wall with the windows never turns red. The lamps of the sign are as big as the sign, or their mirror on the wet
 * asphalt burns to orange. The blue moon stands on the side of the camera: it lights the fighters from the front, and the walls stay
 * darker than they. Small cold lamps take the corner (weak: the wall beside the door must not outshine the glow of the sign), the
 * graffiti, the backs of the fighters and the ladder. A sodium street lamp makes a pool of light on the wall behind the fence; it
 * ends before the fence, the wall there is black on the console. No haze before the windows. All of them die away towards the open
 * edges of the floor and the tops of the walls. */
const Light k_homicide[] = {
    {{2.86f, 2.48f, 0.f}, .28f, {1.f, .03f, .05f}, 1.05f, {1.f, -.32f, 0}, -.08f, .68f, 3.0f, 0, Flicker::Steady},
    {{3.02f, 2.00f, 0.f}, .22f, {1.f, .04f, .045f}, 3.8f, {-.52f, -.85f, 0}, .42f, .94f, 5.0f, .35f, Flicker::Steady},
    {{3.02f, 2.00f, 0.f}, .22f, {1.f, .04f, .045f}, 1.2f, {-.52f, -.85f, 0}, -.10f, .60f, 3.6f, .7f, Flicker::Tube},
    {{1.0f, 2.3f, -5.6f}, .08f, {1.f, .50f, .14f}, 10.f, {.89f, -.45f, -.05f}, .78f, .96f, 7.2f, .3f, Flicker::Steady},
    {{-4.2f, 7.9f, 1.6f}, .55f, {.36f, .43f, 1.f}, 110.f, {.50f, -.85f, -.19f}, .930f, .992f, 17, .02f, Flicker::Steady},
    {{-1.0f, 6.2f, 3.45f}, .5f, {.16f, .36f, 1.f}, 24.f, {.680f, -.722f, -.125f}, .945f, .999f, 13, 0, Flicker::Steady},
    {{-2.0f, 6.0f, .9f}, .5f, {.16f, .36f, 1.f}, 42.f, {0, -.889f, .456f}, .960f, .997f, 13, 0, Flicker::Steady},
    {{1.2f, 6.2f, -.2f}, .5f, {.16f, .36f, 1.f}, 40.f, {-.66f, -.75f, -.02f}, .92f, .992f, 13, 0, Flicker::Steady},
    {{.6f, 5.0f, -1.2f}, .35f, {.20f, .42f, 1.f}, 16.f, {.86f, -.50f, -.08f}, .93f, .995f, 6.5f, 0, Flicker::Steady},
    {{-.4f, 4.4f, -.6f}, .30f, {.62f, .74f, 1.f}, 8.f, {0.f, -.76f, -.65f}, .72f, .97f, 6.5f, 0, Flicker::Steady},      /* the wire and what hangs on it: in 1998 one could make out the leaflets */
};
/* 13 Ruins: eight slits of fire around a ritual floor. */
const Light k_ruins[] = {
    {{1.45f, 1.6f, -3.49f}, .13f, {1.f, .62f, .2f}, .85f, kDown, kAll, 0, 3.4f, .2f, Flicker::Flame},      /* eight flames: each lights its slit, the walls beside it and the edge of the carved ring before it */
    {{3.49f, 1.6f, -1.45f}, .13f, {1.f, .62f, .2f}, .85f, kDown, kAll, 0, 3.4f, .2f, Flicker::Flame},
    {{3.49f, 1.6f, 1.45f}, .13f, {1.f, .62f, .2f}, .85f, kDown, kAll, 0, 3.4f, .2f, Flicker::Flame},
    {{1.45f, 1.6f, 3.49f}, .13f, {1.f, .62f, .2f}, .85f, kDown, kAll, 0, 3.4f, .2f, Flicker::Flame},
    {{-1.45f, 1.6f, 3.49f}, .13f, {1.f, .62f, .2f}, .85f, kDown, kAll, 0, 3.4f, .2f, Flicker::Flame},
    {{-3.49f, 1.6f, 1.45f}, .13f, {1.f, .62f, .2f}, .85f, kDown, kAll, 0, 3.4f, .2f, Flicker::Flame},
    {{-3.49f, 1.6f, -1.45f}, .13f, {1.f, .62f, .2f}, .85f, kDown, kAll, 0, 3.4f, .2f, Flicker::Flame},
    {{-1.45f, 1.6f, -3.49f}, .13f, {1.f, .62f, .2f}, .85f, kDown, kAll, 0, 3.4f, .2f, Flicker::Flame},
    {{1.3f, 6.2f, .9f}, .2f, {.62f, .78f, 1.f}, 4.2f, {-.203f, -.969f, -.141f}, .88f, .982f, 13.f, .3f, Flicker::Steady},      /* the night, aslant through the hole in the roof */
    {{-1.1f, 4.9f, -.8f}, .4f, {1.f, .55f, .27f}, 2.f, {.2159f, -.9637f, .157f}, .8f, .965f, 9.f, .1f, Flicker::Pulse},      /* the glow of all the fires on the ring, against it */
    {{1.3812f, 1.6f, -3.3245f}, .13f, {1.f, .58f, .3f}, 4.f, {-.3827f, .0698f, .9212f}, .6f, .92f, 5.6f, 0, Flicker::Flame},      /* what the same eight throw at the fighters: over most of the floor, which stays darker than they are */
    {{3.3245f, 1.6f, -1.3812f}, .13f, {1.f, .58f, .3f}, 4.f, {-.9212f, .0698f, .3827f}, .6f, .92f, 5.6f, 0, Flicker::Flame},
    {{3.3245f, 1.6f, 1.3812f}, .13f, {1.f, .58f, .3f}, 4.f, {-.9212f, .0698f, -.3827f}, .6f, .92f, 5.6f, 0, Flicker::Flame},
    {{1.3812f, 1.6f, 3.3245f}, .13f, {1.f, .58f, .3f}, 4.f, {-.3827f, .0698f, -.9212f}, .6f, .92f, 5.6f, 0, Flicker::Flame},
    {{-1.3812f, 1.6f, 3.3245f}, .13f, {1.f, .58f, .3f}, 4.f, {.3827f, .0698f, -.9212f}, .6f, .92f, 5.6f, 0, Flicker::Flame},
    {{-3.3245f, 1.6f, 1.3812f}, .13f, {1.f, .58f, .3f}, 4.f, {.9212f, .0698f, -.3827f}, .6f, .92f, 5.6f, 0, Flicker::Flame},
    {{-3.3245f, 1.6f, -1.3812f}, .13f, {1.f, .58f, .3f}, 4.f, {.9212f, .0698f, .3827f}, .6f, .92f, 5.6f, 0, Flicker::Flame},
    {{-1.3812f, 1.6f, -3.3245f}, .13f, {1.f, .58f, .3f}, 4.f, {.3827f, .0698f, .9212f}, .6f, .92f, 5.6f, 0, Flicker::Flame},
};
/* 14 Cage: lava outside throws the ironwork onto everything. */
const Light k_cage[] = {
    {{2.4f, 0.f, 1.1f}, .45f, {1.f, .56f, .15f}, 7.02f, {.673f, .740f, 0.f}, .36f, .88f, 3.9f, 0.f, Flicker::Pulse},      /* fires let into the floor, two along each wall, one strong and one low: hot iron, black above, corners and set ends dark. Yellow as in 1998: red fire on rust made the whole cage one crimson and hid the blood on it. Wide and level with the floor, or the blood mirrors them as yellow spots */
    {{2.4f, 0.f, -1.1f}, .45f, {1.f, .56f, .15f}, 3.12f, {.673f, .740f, 0.f}, .36f, .88f, 3.9f, 0.f, Flicker::Pulse},
    {{-2.4f, 0.f, 1.1f}, .45f, {1.f, .56f, .15f}, 6.24f, {-.673f, .740f, 0.f}, .36f, .88f, 3.9f, 0.f, Flicker::Pulse},
    {{-2.4f, 0.f, -1.1f}, .45f, {1.f, .56f, .15f}, 3.22f, {-.673f, .740f, 0.f}, .36f, .88f, 3.9f, 0.f, Flicker::Pulse},
    {{1.1f, 0.f, 2.4f}, .45f, {1.f, .56f, .15f}, 6.24f, {0.f, .740f, .673f}, .36f, .88f, 3.9f, 0.f, Flicker::Pulse},
    {{-1.1f, 0.f, 2.4f}, .45f, {1.f, .56f, .15f}, 3.64f, {0.f, .740f, .673f}, .36f, .88f, 3.9f, 0.f, Flicker::Pulse},
    {{1.1f, 0.f, -2.4f}, .45f, {1.f, .56f, .15f}, 7.28f, {0.f, .740f, -.673f}, .36f, .88f, 3.9f, 0.f, Flicker::Pulse},
    {{-1.1f, 0.f, -2.4f}, .45f, {1.f, .56f, .15f}, 3.74f, {0.f, .740f, -.673f}, .36f, .88f, 3.9f, 0.f, Flicker::Pulse},
    {{0.f, -1.5f, 0.f}, .65f, {1.f, .46f, .11f}, 17.f, {0.f, 1.f, 0.f}, -.05f, .08f, 22.f, .4f, Flicker::Pulse},      /* the fire below: up through the cracks (soft, or it paints hard spots on wet legs) and, passing under the foot of the walls, on the cages outside, 12.6 m away, which nothing else reaches. Not down on the lava, whose pure red would come back */
    {{3.0f, 4.3f, 3.0f}, .16f, {.88f, .95f, 1.f}, 38.f, {-.552f, -.625f, -.552f}, .84f, .96f, 7.6f, 0.f, Flicker::Steady},      /* the key across the ring and a weaker one against it: cold, so the floor is the slate of 1998 and the fighters stand out of the fire; they end before the far wall. No haze: a shaft stands as a grey beam in the corner */
    {{-3.0f, 4.3f, -3.0f}, .16f, {.66f, .84f, 1.f}, 18.f, {.552f, -.625f, .552f}, .84f, .96f, 7.6f, 0.f, Flicker::Steady},
};
/* 15 Practice: a rusted pen under two bare lamps, a warm and a pale one, which shine at the fighters and leave the posts in the dark; the fire outside comes in low through the grates of its four walls. */
const Light k_practice[] = {
    {{2.6f, 2.8f, 3.1f}, .09f, {1, .82f, .57f}, 52, {-.615f, -.292f, -.733f}, .829f, .982f, 8.2f, 0, Flicker::Steady},      /* the warm lamp: from the corner by the camera across the ring, so flat that it meets the fighters and only grazes the floor */
    {{-3.1f, 2.9f, -1.8f}, .09f, {.8f, .9f, 1}, 30, {.799f, -.309f, .516f}, .883f, .982f, 8.6f, 0, Flicker::Tube},      /* the pale one against it: their edges, and the front when the camera has gone round */
    {{-.7f, 2.7f, -.6f}, .06f, {1, .82f, .57f}, .85f, kDown, kAll, 0, 12, 0, Flicker::Steady},      /* what little of the two reaches the posts */
    {{.8f, 2.8f, .7f}, .06f, {.8f, .9f, 1}, .55f, kDown, kAll, 0, 12, 0, Flicker::Steady},
    {{0, 1.1f, -3.2f}, .34f, {1, .08f, .022f}, 2.4f, {0, .054f, .9985f}, .18f, .85f, 5.6f, .1f, Flicker::Pulse},      /* the fire outside, low through the four grates */
    {{-3.2f, 1.1f, 0}, .34f, {1, .08f, .022f}, 2.4f, {.9985f, .054f, 0}, .18f, .85f, 5.6f, .1f, Flicker::Pulse},
    {{0, 1.1f, 3.2f}, .34f, {1, .08f, .022f}, 2.4f, {0, .054f, -.9985f}, .18f, .85f, 5.6f, .1f, Flicker::Pulse},
    {{3.2f, 1.1f, 0}, .34f, {1, .08f, .022f}, 2.4f, {-.9985f, .054f, 0}, .18f, .85f, 5.6f, .1f, Flicker::Pulse},
};

#define RIG(n) n, (int)(sizeof n / sizeof n[0])
const Rig k_rigs[] = {
    /* stage, lights, ambient, fog rgb, density, height, emission, exposure, adapt, baked, reflect, gain, saturation, contrast, wet, rim, fire */
    {15, RIG(k_practice), {.010f, .011f, .015f}, {1.f, .93f, .86f}, .003f, .40f, .06f, .70f, .34f, .30f, .075f, {1.f, 1.f, .98f}, 1.05f, .20f, .30f, {.75f, .90f, 1.22f}},
    {4, RIG(k_flesh), {.015f, .021f, .032f}, {.86f, .94f, 1.f}, .006f, .42f, 3.0f, .97f, .45f, .08f, .15f, {.97f, 1.f, 1.04f}, 1.07f, .20f, .80f, {.51f, .68f, .95f}},
    {5, RIG(k_anguish), {.016f, .019f, .018f}, {.96f, .8f, .64f}, .0034f, .38f, 4.8f, .70f, .22f, .08f, .1f, {1.f, 1.f, .98f}, 1.12f, .22f, .4f, {.42f, .58f, .70f}, {.60f, 1.32f, .03f}},
    {6, RIG(k_crematorium), {.010f, .012f, .018f}, {1.f, .86f, .74f}, .0068f, .34f, 11.5f, .98f, .35f, .10f, .12f, {1.01f, 1.f, .98f}, 1.10f, .24f, .68f, {.40f, .56f, .80f}},
    {8, RIG(k_lavatory), {.007f, .013f, .009f}, {.70f, 1.f, .80f}, .0040f, .34f, 3.0f, .90f, .35f, .08f, .14f, {.98f, 1.01f, .98f}, 1.12f, .32f, 1.f, {.60f, .96f, .72f}},
    {9, RIG(k_asylum), {.006f, .007f, .009f}, {.94f, .97f, 1.f}, .0022f, .30f, 3.0f, .80f, .30f, .05f, .31f, {.99f, 1.f, 1.02f}, 1.07f, .26f, .30f, {.98f, 1.02f, 1.10f}},
    {10, RIG(k_sewer), {.007f, .009f, .007f}, {1.f, 1.f, .80f}, .045f, .50f, 3.2f, .96f, .30f, .10f, .07f, {1.01f, 1.f, .94f}, 1.08f, .18f, .8f, {.90f, .90f, .76f}},
    {11, RIG(k_cell), {.008f, .020f, .050f}, {.60f, .80f, 1.f}, .0068f, .36f, 3.0f, .92f, .50f, .05f, .13f, {.98f, .98f, 1.09f}, 1.16f, .22f, .85f, {.36f, .47f, .66f}},
    {12, RIG(k_homicide), {.009f, .012f, .032f}, {.58f, .66f, 1.f}, .006f, .30f, 2.6f, 1.02f, .50f, .10f, .11f, {1.f, .99f, 1.05f}, 1.17f, .20f, 1.f, {.92f, .90f, .97f}},
    {13, RIG(k_ruins), {.005f, .007f, .010f}, {1.f, .90f, .76f}, .0018f, .36f, 2.f, .94f, .30f, .0f, .052f, {1.f, 1.f, 1.f}, 1.03f, .23f, .38f, {.38f, .31f, .24f}, {1.25f, 2.20f, 0.f}},
    {14, RIG(k_cage), {.024f, .034f, .010f}, {1.f, .62f, .42f}, .0030f, .30f, .8f, .98f, .45f, .06f, .10f, {1.02f, .99f, .96f}, 1.03f, .22f, .36f, {.76f, .64f, .60f}},
};
#undef RIG
#undef TORCH
