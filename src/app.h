#pragma once

/*
 * app - the Subworlds client itself: two scenes in one raylib
 * window.
 *
 * The Upworld scene is the local 3D menu the Subworlds design
 * round settled on 2026-12-23: not an Axon world, no network,
 * no other participants - the player's own capsule, the
 * worlds below as floating choices, and Enter to step into
 * one. The world scene is the Axon client: hello on the
 * websocket, the family home as a few wall boxes (step 1's
 * hardcoded layout), the other participants as capsules with
 * name labels, WASD + mouse movement sent as movement intent,
 * and text chat.
 *
 * Step 2 adds voice (push-to-talk PCM and per-speaker
 * playback) and an API login scene in front of the Upworld:
 * email + password in, the EgoLink-proven login ->
 * useridissue flow behind it, and the issued userid becomes
 * the hello's second half. A config that still carries both
 * apikey and userid skips the login scene, as in step 1.
 *
 * Step 3 makes the world data: on entry the client prefetches
 * the configured world's map from the API (mapget) and
 * builds the scene from its objects; if Axon's WELCOME puts
 * the player in another world (the account's worldid decides
 * that, not the config), the landed world's map is fetched
 * instead. Step 1's hardcoded house stays as the fallback
 * for a world without a map.
 * Step 4 slice 1 gives blocks with a `script` a small
 * JavaScript life of their own (smartscript): colour,
 * label, offset and events, under a hard per-call budget.
 *
 * Step 5 gives blocks real shapes and surfaces: a `mesh`
 * type with its own vertices/indices/normals/uvs, a
 * `rotation` for every shape (scripts get getRotation/
 * setRotation next to the offset pair), and built-in
 * textures and materials that the map only NAMES - the
 * client generates the textures procedurally and holds
 * the shaders itself, so no image or shader code ever
 * arrives as map data. Every block draws through its own
 * raylib Model. No avatars, no world editing yet.
 */

#include "raylib.h"

#include "config.h"
#include "commons.h"
#include "buspackage.h"
#include "websocketclient.h"
#include "apiclient.h"
#include "audio.h"
#include "worldmap.h"
#include "smartscript.h"

#define APP_MAXPEERS 64
#define APP_MAXCHATLINES 10
#define APP_CHATLINELENGTH 512

typedef struct {
    BOOL used;
    uint32_t participant;
    char name[128];
    char type[32];
    float px;
    float py;
    float pz;
    float heading;
    int state;
    BOOL speaking;
} APPPEER;

typedef struct {
    CONFIG *config;             /* borrowed; main owns it */
    int scene;                  /* APP_SCENELOGIN, APP_SCENEUPWORLD or APP_SCENEWORLD */
    BOOL quit;
    char status[256];           /* one status/error line, shown in both scenes */

    /* step 2 login: the credentials for the Axon hello.
       hellouserid is either the config fallback's userid or
       the token the API issued after login; it and the
       login form's password live in memory only. */
    char hellouserid[512];
    char loginemail[128];
    char loginpassword[128];
    int loginfield;             /* 0 = email, 1 = password */
    char loginstatus[256];
    BOOL loginpending;          /* Enter pressed; the call runs after the frame is drawn */

    /* step 2 voice */
    AUDIO *audio;
    BOOL audiostarted;
    BOOL talking;               /* V is held and the mic is streaming */

    /* step 3 + 4: the API client outlives the login scene
       so world entry can mapget on its session (or on the
       Api-Token alone, for the config fallback). map is the
       world's objects as data; scripts their JavaScript.
       Without a map from the API, map stays NULL and the
       built-in house is drawn; mapstatus says which, on the
       debug line. */
    APICLIENT *api;
    WORLDMAP *map;
    SMARTSCRIPTS *scripts;

    /* step 5: one raylib Model per block (blockmodels runs
       parallel to map->blocks; blockmodelused marks the
       ones that built), and the built-in textures and
       material shaders the map's names resolve to. All GL
       state: built lazily inside APP_RUN, freed before
       CloseWindow (APP_DESTROY only backstops). */
    Model *blockmodels;
    BOOL *blockmodelused;
    int blockmodelcount;
    Texture2D gfxtextures[WORLDMAPTEXTURE_COUNT];
    Shader gfxmetal;
    Shader gfxemissive;
    Shader gfxwater;
    int gfxwatertime;           /* the water shader's "time" uniform; -1 = not found */
    int gfxmetalcamera;         /* the metal shader's "cameraPosition" uniform; -1 = not found */
    BOOL gfxready;

    BOOL mapfromapi;
    long long mapworldid;       /* the world the current map was fetched for; 0 = none yet */
    BOOL maprefetchpending;     /* WELCOME landed elsewhere; APP_RUN refetches outside the callback */
    char mapstatus[224];

    /* the world scene's Axon connection */
    WEBSOCKETCLIENT *client;
    char axonhost[256];         /* parsed out of config->axonurl; the buffers */
    char axonpath[256];         /* outlive the client, so they live here */
    BOOL welcomed;
    uint32_t participant;
    long long id;
    char name[128];
    long long worldid;
    BOOL canspeak;
    BOOL canmove;
    int tickrate;

    /* own body, integrated locally with Axon's own numbers
       (walk 1.6 m/s, run 4.5 m/s, reality.c) as a prediction;
       Axon owns the real position and its nearby updates are
       what the other clients see */
    float px;
    float py;
    float pz;
    float heading;
    float pitch;
    float inputx;
    float inputz;
    int inputstate;
    float sendtimer;

    APPPEER peers[APP_MAXPEERS];

    /* text chat */
    BOOL chatopen;
    char chatinput[256];
    char chatlines[APP_MAXCHATLINES][APP_CHATLINELENGTH];
    int chatlinecount;

    /* step 1.1 diagnostics, shown on the debug line under
       the world scene's status line: what the network path
       costs per frame and what Axon actually sends, so a
       stutter can be read instead of guessed at */
    double servicelastms;       /* WEBSOCKETCLIENT_SERVICE time, last frame */
    double servicemaxms;        /* and the slowest frame since entering */
    int countcontrol;           /* packages this second, by group: control */
    int countmovement;          /* (welcome/error/presence/speaking/...), */
    int countchat;              /* movement, chat, pcm, other */
    int countpcm;
    int countother;
    int showncontrol;           /* the last full second's counts, on screen */
    int shownmovement;
    int shownchat;
    int shownpcm;
    int shownother;
    double countwindow;         /* seconds into the current count window */
    int disconnects;            /* connected -> disconnected transitions */
    BOOL wasconnected;

    float upworldyaw;           /* the Upworld camera's slow orbit */
} APP;

#define APP_SCENEUPWORLD 0
#define APP_SCENEWORLD 1
#define APP_SCENELOGIN 2

APP *APP_CREATE(CONFIG *config);
void APP_DESTROY(APP *v);
/* Runs the window until the player closes it. */
void APP_RUN(APP *v);
