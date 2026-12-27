#pragma once

/*
 * smartscript - the JavaScript half of a smart block
 * (step 4, slice 1: client-side presentation behaviour).
 *
 * A block whose map entry carries a `script` gets its own
 * QuickJS runtime and context here when the map loads -
 * one per block, so a script can only ever touch its own
 * block. The script sees a small API and nothing else:
 *
 *   getColour() -> [r, g, b]     setColour(r, g, b)
 *   getLabel()  -> "..."         setLabel("...")
 *   getPosition() -> [x, y, z]   (the position in the map)
 *   getOffset() -> [x, y, z]     setOffset(x, y, z)
 *   getRotation() -> [rx, ry, rz]  setRotation(rx, ry, rz)
 *                                (step 5; degrees, the map's
 *                                rotation first)
 *   setLight(r, g, b [, intensity [, range]])
 *                                (step 6: the block as a
 *                                point light - colour 0-255,
 *                                intensity 0-4, range in
 *                                metres; the map's `light`
 *                                object in call form)
 *   getLight()  -> [r, g, b, intensity, range], or an
 *                                empty array when the block
 *                                is not a light
 *   timeOfDay() -> the local time of day in hours,
 *                                [0, 24) (step 6; the clock
 *                                daylight.c drives the sun
 *                                with, so a lamp can follow
 *                                dusk)
 *   now()       -> world clock, seconds since world entry
 *   log("...")  -> the client's log, prefixed with the id
 *   fields      -> the block's `fields` object from the map
 *
 * and may define event functions the host calls:
 *
 *   onTick(dt)    every frame, dt in seconds
 *   onApproach()  the player came within 2.5 m (once, until
 *                 he leaves again)
 *   onLeave()     the player left that range
 *   onUse()       the player pressed E while near
 *
 * The hard budget of the 2026-12-23 decision, in client
 * form: every call runs under a wall-clock deadline watched
 * by QuickJS's interrupt handler (default 100 ms, and a
 * 16 MB memory limit per runtime). A script that overruns -
 * while (true) {} is the textbook case - is interrupted,
 * PAUSED (its block is never called again; the pause and
 * the reason land in the log and in the app's debug area),
 * and can never hang or crash the client. A script that
 * fails to load, or throws, is paused the same way.
 *
 * No file, network or system access exists in these
 * contexts: QuickJS starts bare and this module adds only
 * the functions above. Server-side execution, objects as
 * Axon participants and in-world editing are later slices,
 * not this one.
 */

#include "commons.h"
#include "worldmap.h"

/* How close (horizontal metres) counts as "near" a block,
   for onApproach/onLeave and for onUse. */
#define SMARTSCRIPT_APPROACHRADIUS 2.5

typedef struct {
    WORLDMAPBLOCK *block;   /* borrowed from the map */
    void *runtime;          /* JSRuntime* */
    void *context;          /* JSContext* */
    double deadline;        /* monotonic seconds; the running call's budget end */
    BOOL loaded;            /* the source evaluated without an error */
    void *owner;            /* SMARTSCRIPTS*, for now() and the pause bookkeeping */
} SMARTSCRIPTBLOCK;

typedef struct {
    WORLDMAP *map;          /* borrowed */
    SMARTSCRIPTBLOCK *scripts;
    int count;
    double clock;           /* world clock: seconds since world entry */
    double budgetms;        /* per-call budget, SMARTSCRIPTS_DEFAULTBUDGETMS unless set */
    int pausedcount;        /* scripts paused so far (budget, throw, load error) */
    char lasterror[256];    /* the latest pause, in words, for the debug line */
} SMARTSCRIPTS;

#define SMARTSCRIPTS_DEFAULTBUDGETMS 100.0

/* Creates one runtime per scripted block in the map and
   evaluates every script. Never fails the world: a map
   without scripts gives an empty set, a broken script a
   paused block. Returns NULL only without memory. */
SMARTSCRIPTS *SMARTSCRIPTS_CREATE(WORLDMAP *map);
void SMARTSCRIPTS_DESTROY(SMARTSCRIPTS *v);

/* Sets the per-call budget in milliseconds (the tests use
   a small one; the client keeps the default). */
void SMARTSCRIPTS_SETBUDGET(SMARTSCRIPTS *v, double budgetms);

/* Advances the world clock, works out who is near which
   block (firing onApproach/onLeave on the edges) and calls
   every live script's onTick(dt). Player position is the
   local player's feet, as the app tracks it. */
void SMARTSCRIPTS_TICK(SMARTSCRIPTS *v, float dt, float px, float py, float pz);

/* Fires onUse on the nearest scripted block within reach
   of the given position. TRUE when one was used. */
BOOL SMARTSCRIPTS_USE(SMARTSCRIPTS *v, float px, float py, float pz);
