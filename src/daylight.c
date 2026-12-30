#define _POSIX_C_SOURCE 199309L

#include "daylight.h"

#include <math.h>
#include <time.h>

static const float DAYLIGHT_PI = 3.14159265358979323846f;

static float DAYLIGHT_CLAMPF(float value, float low, float high)
{
    if(value < low)
    {
        return low;
    }
    if(value > high)
    {
        return high;
    }
    return value;
}

static float DAYLIGHT_MIXF(float from, float to, float t)
{
    return from + (to - from) * t;
}

void DAYLIGHT_FROMTIME(int hour, int minute, DAYLIGHT *v)
{
    if(!v)
    {
        return;
    }
    if(hour < 0) hour = 0;
    if(hour > 23) hour = 23;
    if(minute < 0) minute = 0;
    if(minute > 59) minute = 59;

    float hours = (float)hour + (float)minute / 60.0f;

    /* The sun's path: angle 0 at the 06:00 rise, a
       quarter turn at noon, a half turn at the 18:00
       set. x runs from east (+x at dawn) to west, y is
       the height, and z keeps a fixed southern tilt so
       the light never travels in the world's flat
       plane. */
    float angle = (hours - 6.0f) * (DAYLIGHT_PI / 12.0f);
    float rawx = cosf(angle);
    float rawy = sinf(angle);
    float rawz = 0.35f;
    float length = sqrtf(rawx * rawx + rawy * rawy + rawz * rawz);
    v->sunx = rawx / length;
    v->suny = rawy / length;
    v->sunz = rawz / length;

    /* Daylight ramps a little before the geometric rise
       and lingers a little after the set: the twilight
       band. Full day once the sun is properly up. */
    float day = DAYLIGHT_CLAMPF((rawy + 0.10f) / 0.55f, 0.0f, 1.0f);
    v->dayfactor = day;
    v->sunintensity = day;

    /* The sun's colour warms as it sinks: white-gold
       high up, deep orange on the horizon. Below the
       horizon the warmth stays but the intensity is
       already 0. */
    float warmth = 1.0f - DAYLIGHT_CLAMPF(rawy * 1.6f, 0.0f, 1.0f);
    v->sunr = 1.0f;
    v->sung = DAYLIGHT_MIXF(0.96f, 0.50f, warmth);
    v->sunb = DAYLIGHT_MIXF(0.88f, 0.22f, warmth);

    /* Ambient: a low blue-grey at night (never pitch
       black - the world stays readable), a neutral
       grey by day. */
    v->ambientr = DAYLIGHT_MIXF(0.10f, 0.38f, day);
    v->ambientg = DAYLIGHT_MIXF(0.12f, 0.40f, day);
    v->ambientb = DAYLIGHT_MIXF(0.20f, 0.44f, day);

    /* Sky: night to day by the day factor, then a
       sunset glow mixed in while the sun sits near the
       horizon (either side of it, not deep into the
       night). */
    float glow = DAYLIGHT_CLAMPF(1.0f - fabsf(rawy) * 2.0f, 0.0f, 1.0f);
    if(rawy < -0.2f)
    {
        glow = 0.0f;
    }
    float horizonr = DAYLIGHT_MIXF(10.0f, 168.0f, day);
    float horizong = DAYLIGHT_MIXF(12.0f, 204.0f, day);
    float horizonb = DAYLIGHT_MIXF(28.0f, 238.0f, day);
    horizonr = DAYLIGHT_MIXF(horizonr, 252.0f, glow * 0.7f);
    horizong = DAYLIGHT_MIXF(horizong, 148.0f, glow * 0.7f);
    horizonb = DAYLIGHT_MIXF(horizonb, 76.0f, glow * 0.7f);
    v->skyr = (int)(horizonr + 0.5f);
    v->skyg = (int)(horizong + 0.5f);
    v->skyb = (int)(horizonb + 0.5f);
    float zenithr = DAYLIGHT_MIXF(5.0f, 64.0f, day);
    float zenithg = DAYLIGHT_MIXF(8.0f, 128.0f, day);
    float zenithb = DAYLIGHT_MIXF(20.0f, 214.0f, day);
    zenithr = DAYLIGHT_MIXF(zenithr, 120.0f, glow * 0.35f);
    zenithg = DAYLIGHT_MIXF(zenithg, 80.0f, glow * 0.35f);
    zenithb = DAYLIGHT_MIXF(zenithb, 120.0f, glow * 0.35f);
    v->zenithr = (int)(zenithr + 0.5f);
    v->zenithg = (int)(zenithg + 0.5f);
    v->zenithb = (int)(zenithb + 0.5f);

    /* The stars fade in as the day factor falls; by
       mid-morning they are gone entirely. */
    v->staralpha = DAYLIGHT_CLAMPF(1.0f - day * 1.8f, 0.0f, 1.0f);

    /* Step 7a: lit windows follow the same fall - dark
       while the day is up, warming on through dusk and
       full (1.5) in the deep night, so a city's glass
       starts to glow before the stars are fully out. */
    v->windowglow = DAYLIGHT_CLAMPF((0.72f - day) / 0.72f, 0.0f, 1.0f) * 1.5f;
}

void DAYLIGHT_SPACE(DAYLIGHT *v)
{
    if(!v)
    {
        return;
    }
    /* A steady sun from a fixed direction, normalised. */
    float length = sqrtf(0.45f * 0.45f + 0.75f * 0.75f + 0.35f * 0.35f);
    v->sunx = 0.45f / length;
    v->suny = 0.75f / length;
    v->sunz = 0.35f / length;
    v->dayfactor = 0.8f;
    v->sunintensity = 0.9f;
    v->sunr = 1.0f;
    v->sung = 0.98f;
    v->sunb = 0.95f;
    v->ambientr = 0.10f;
    v->ambientg = 0.10f;
    v->ambientb = 0.13f;
    v->staralpha = 1.0f;
    /* Step 7a: a habitat's windows burn against the
       black sky - a steady glow, a shade under the
       daynight cycle's deepest night. */
    v->windowglow = 1.2f;
    v->skyr = 2;
    v->skyg = 2;
    v->skyb = 6;
    v->zenithr = 0;
    v->zenithg = 0;
    v->zenithb = 2;
}

void DAYLIGHT_NOW(DAYLIGHT *v)
{
    time_t now = time(NULL);
    struct tm local;
    localtime_r(&now, &local);
    DAYLIGHT_FROMTIME(local.tm_hour, local.tm_min, v);
}

float DAYLIGHT_FOGFACTOR(float distance, float density)
{
    if(density <= 0.0f || distance <= 0.0f)
    {
        return 0.0f;
    }
    float x = density * distance;
    float factor = 1.0f - expf(-x * x);
    return DAYLIGHT_CLAMPF(factor, 0.0f, 1.0f);
}
