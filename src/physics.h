#pragma once

/*
 * physics - the local player's body in the world
 * (step 8: collision and gravity).
 *
 * Until this step the player was a ghost: the local
 * prediction in app.c integrated x/z at Axon's speeds and
 * the height never changed after the spawn, so you could
 * walk through every wall and door the maps draw. This
 * module gives the player a body - an axis-aligned box,
 * 0.6 m across and 1.8 m tall (the eye stays at 1.62 m,
 * where app.c has always put the camera) - and moves it
 * through a list of axis-aligned collision boxes with
 * gravity, jumping and a small step-up, one frame at a
 * time.
 *
 * The collision boxes come from the same blocks the
 * client draws: a box block exactly, a sphere or a mesh
 * by its bounding box, always at the block's position
 * plus the offset its script drives - so the sliding
 * front door is a wall when it is shut and pushes you
 * when it closes on you. app.c rebuilds the list every
 * frame from the map (or from the built-in house when
 * there is no map) and hands it over; this module knows
 * nothing about maps, blocks or raylib, so the test
 * suite can pin the resolver directly.
 *
 * The movement model is axis-separated: a step moves
 * and resolves x, then z, then y, substepped so no
 * substep travels more than PHYSICS_MAXSTEPDIST metres
 * (a thin wall cannot be tunnelled through at run speed
 * or on a slow frame). A step-up of PHYSICS_STEPHEIGHT
 * lets the player walk up curbs and door steps without
 * jumping, but never climb a wall. After the axes, a
 * push-out pass resolves whatever still overlaps - that
 * is how a moving block (the door) shoves the player
 * instead of swallowing him: the player leaves along
 * the smallest penetration, and an exit that would push
 * him under the world floor is never chosen, so a block
 * can never crush or trap him.
 *
 * Gravity is a game-feel 24 m/s^2 (not 9.8: at walking
 * scale real gravity feels like slow motion) and the
 * jump velocity 8 m/s, which tops out at about 1.33 m -
 * onto a crate or a low roof, never over a house wall.
 * Falling is capped at 40 m/s.
 *
 * The Axon-side follow-up has landed (2026-12-26, the
 * same evening): Axon now runs this same module over
 * the same blocks (axon/src/physics.c - the two copies
 * must stay numerically identical, constants included),
 * the Space press rides the movement intent as a jump
 * flag, and the broadcast height is the server's settled
 * py, so other participants see you standing on the
 * roof too. One divergence remains, by design: scripted
 * blocks. A script's offset lives only in this client,
 * so the door here slides and pushes you, while Axon
 * collides against the door's static map position -
 * until server-side scripts exist, the door is the one
 * thing the two sides can disagree about.
 */

#include "commons.h"

/* The player's half extent in x and z: 0.3 m, the same
   radius Axon's own MAP_COLLIDE uses in reality.c, so
   the local body and the server's idea of it agree on
   how wide a person is. */
#define PHYSICS_HALFEXTENT 0.3f

/* The player's height: 1.8 m. The camera sits at
   feet + 1.62 m (app.c), inside the box, as eyes do. */
#define PHYSICS_HEIGHT 1.8f

/* Gravity, m/s^2 - a game-feel value, see the header. */
#define PHYSICS_GRAVITY 24.0f

/* Jump start velocity, m/s: apex v^2 / 2g = 1.33 m. */
#define PHYSICS_JUMPVELOCITY 8.0f

/* Falling never gets faster than this, m/s. */
#define PHYSICS_MAXFALLSPEED 40.0f

/* The tallest ledge a walking player steps up without
   jumping: curbs, door steps, a low crate's edge. */
#define PHYSICS_STEPHEIGHT 0.5f

/* No substep moves the body further than this, so a
   thin wall always gets its chance to block. */
#define PHYSICS_MAXSTEPDIST 0.1f

/* One axis-aligned collision box, world coordinates. */
typedef struct {
    float minx, miny, minz;
    float maxx, maxy, maxz;
} PHYSICSBOX;

/* The player's body: feet position, vertical velocity
   and whether he stands on something. Horizontal
   velocity is not kept - the caller passes each frame's
   wished displacement in, exactly the way Axon's intent
   model works (the wish is input direction x speed x
   time; this module decides how much of it happens). */
typedef struct {
    float px, py, pz;   /* the feet: the body's lowest point */
    float vy;           /* vertical velocity, m/s */
    BOOL onground;      /* standing on the floor or a box top */
} PHYSICS;

/* Places the body at a spawn point, at rest. The first
   PHYSICS_STEP settles whether he stands on something. */
void PHYSICS_INIT(PHYSICS *v, float px, float py, float pz);

/* Moves the body one frame. wishx/wishz are the wished
   horizontal displacement for this frame in metres
   (already direction x speed x dt, computed by the
   caller from the input); jump is TRUE only on the
   frame the jump key goes down. floory is the world's
   floor height - the ground plane under everything,
   which the body can never fall below. dt is the frame
   time in seconds; the step substeps internally, so a
   long frame is safe to pass. */
void PHYSICS_STEP(PHYSICS *v, const PHYSICSBOX *boxes, int count,
                  float floory, float wishx, float wishz,
                  BOOL jump, float dt);
