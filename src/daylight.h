#pragma once

/*
 * daylight - the sun, the sky colours and the ambient
 * light for a time of day (step 6).
 *
 * The Subworlds design round settled that a world's time
 * is the family timezone with a real day/night cycle
 * (decision 37, 2026-12-23); this module is the pure math
 * under it. Given an hour and minute it works out where
 * the sun stands, how strong the daylight is, what colour
 * the sun and the sky wear, how much ambient light the
 * scene keeps, and how visible the stars are. app.c feeds
 * the answers to the lighting shader and the sky; the
 * module itself has no raylib and no clock of its own, so
 * the test suite can pin the math directly. DAYLIGHT_NOW
 * is the one impure entry: it reads the system local time
 * (the family timezone, on the machine the client runs
 * on) and forwards it.
 *
 * The sun's path is deliberately simple: it rises due
 * east at 06:00, stands highest at 12:00 and sets due
 * west at 18:00, tilted a little towards the south (the
 * +z side) so shadows never fall in a flat line. The day
 * factor is 0 through the night, climbs through the
 * morning twilight, is 1 from mid-morning to mid-
 * afternoon, and falls back through the evening. There
 * is no season and no latitude: every day is an equinox.
 * A later step can argue about solstices; this one only
 * had to make dusk feel like dusk.
 */

typedef struct {
    float sunx, suny, sunz;     /* unit direction TOWARDS the sun */
    float dayfactor;            /* 0 = deep night, 1 = full day */
    float sunr, sung, sunb;     /* the sun's colour, 0..1 */
    float sunintensity;         /* the sun's strength for the shader (dayfactor-shaped) */
    float ambientr, ambientg, ambientb; /* ambient light colour, 0..1 */
    float staralpha;            /* 0..1: how visible the stars are */
    int skyr, skyg, skyb;       /* sky colour at the horizon, 0..255 */
    int zenithr, zenithg, zenithb; /* sky colour overhead, 0..255 */
} DAYLIGHT;

/* The whole computation, pure: same hour and minute in,
   same daylight out. Hour is 0..23, minute 0..59;
   out-of-range values are clamped into the day. */
void DAYLIGHT_FROMTIME(int hour, int minute, DAYLIGHT *v);

/* A fixed sky for the `space` worlds (other regions,
   other planets): no cycle at all - a steady sun from a
   fixed direction, a black sky and the stars full on. */
void DAYLIGHT_SPACE(DAYLIGHT *v);

/* Reads the system local time and forwards it to
   DAYLIGHT_FROMTIME. */
void DAYLIGHT_NOW(DAYLIGHT *v);
