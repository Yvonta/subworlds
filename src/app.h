#pragma once

/*
 * app - the Subworlds client itself: two scenes in one raylib
 * window.
 *
 * The Upworld scene is the local 3D menu the Subworlds design
 * round settled on 2026-12-23: not an Axon world, no network,
 * no other participants - the player's own capsule, and the
 * worlds as doors in the scene to step through. After a
 * login the doors are the account's worlds (the API's
 * worldlist: owned or member), one door each, labelled with
 * the world's name; the configured worldid's door is
 * preselected, and the account's current world wears a gold
 * sphere. Clicking a door (or the arrow keys) selects it;
 * clicking it again, or Enter, steps through: the client
 * first sets the account's world with the API's worldset
 * (on the login session), so the WELCOME that follows lands
 * the player in the chosen world for real. Without a login
 * (the config fallback) there is one door, for the
 * configured world, and no worldset to call. The world scene is the Axon client: hello on the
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
 *
 * Step 6 gives the world light: one unified lighting
 * path for every block - a directional sun that follows
 * the time of day (daylight.c; the world's time is the
 * family timezone) and casts shadows from a shadow-map
 * pass, an ambient term, and per-block point lights (a
 * block's `light` field, or a script's setLight; the
 * nearest APP_MAXPOINTLIGHTS burn). The sky is a drawn
 * skybox that follows the same clock - day gradient,
 * sunset warmth, night with stars - and a map may name
 * the `space` sky instead: black, with the stars full
 * on, for other regions and planets. The built-in
 * textures are generated at 1024x1024 now, each with a
 * generated normal map the lighting shader reads, and a
 * texture name may also resolve to an image file in a
 * textures/ folder (see APP_RESOLVETEXTURE in app.c);
 * the map still only names it.
 *
 * Step 8 gives the player a body (physics.c): an AABB
 * that collides with the blocks - boxes exactly, spheres
 * and meshes by their bounding box, at the position plus
 * the offset a script drives, so the sliding door blocks
 * and pushes - with gravity, jumping (Space) and a small
 * step-up for curbs and door steps. The movement intent
 * to Axon is unchanged; the physics is the local
 * prediction growing up, and it stays local (physics.h
 * spells out what that means for other participants).
 *
 * Step 7a gives the world its night finish (Dirk named
 * the rendering programme on 2026-12-28; 7a is its first
 * part): the lit shader gains emissive maps (a block's
 * material may carry one - the built-in glass texture's
 * is a grid of windows that lights up as the day fails,
 * an external texture may bring a `<name>_emissive`
 * file) with a strength per named material, and a
 * distance fog in the sky's horizon colour (the map's
 * top-level `fog` field, or the client default). The
 * world scene then renders through a post chain - an
 * HDR scene target, a bright pass and blur for bloom,
 * and an ACES filmic composite - while the window asks
 * for MSAA 4x, which covers the direct path the client
 * falls back to when no target completes (and the
 * other scenes). Every stage degrades with one log
 * line, the shadow fallback's shape.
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
#include "daylight.h"
#include "physics.h"

#define APP_MAXPEERS 64
#define APP_MAXCHATLINES 10
#define APP_CHATLINELENGTH 512

/* Step 6: how many block point lights the lighting
   shader can burn at once. A world may carry more
   lights than this; the nearest ones to the camera
   win, the rest simply do not light (their blocks
   still draw, and still glow if their material is
   emissive). */
#define APP_MAXPOINTLIGHTS 8

/* Step 6: how many distinct external texture names the
   client resolves per run; the cache is per world load
   in practice (freed with the rest of the GL state). */
#define APP_MAXFILETEXTURES 32

/* Step 7a: the fog density the client lays over a world
   whose map names none (exp2 curve, see
   DAYLIGHT_FOGFACTOR): at 30 m a breath of haze, at
   100 m the far side of a city well softened, at 150 m
   nearly gone into the sky's horizon colour. A map may
   name its own density, or "off", with the top-level
   `fog` field (worldmap.h). */
#define APP_FOGDEFAULTDENSITY 0.011f

/* One compiled lighting shader (app.c) and the
   locations of the uniforms the frame loop feeds it:
   the sun and ambient from daylight.c, the shadow map,
   the per-draw material terms, and the point-light
   arrays (one location per array element, the shape
   raylib's own lighting example uses). time is only
   found on the water variant. A location is -1 when
   the shader does not declare that uniform.
   Step 7a adds the emissive map (raylib binds a
   material's emission map to texture unit 5; the
   sampler location is read once and pointed at that
   unit) and the fog pair (the horizon colour and the
   density, fed per frame beside the sun). */
typedef struct {
    Shader shader;
    int sundirection;
    int suncolour;
    int ambientcolour;
    int cameraposition;
    int lightviewproj;
    int shadowmap;
    int shadowtexel;
    int shadowenabled;
    int emissive;
    int emissivemap;
    int useemissivemap;
    int fogcolour;
    int fogdensity;
    int specular;
    int usenormal;
    int pointcount;
    int time;
    int pointpos[APP_MAXPOINTLIGHTS];
    int pointcol[APP_MAXPOINTLIGHTS];
    int pointrange[APP_MAXPOINTLIGHTS];
} APPLITSHADER;

/* Step 6: one external texture name, resolved once:
   the image file the lookup found (or not), its normal
   map (the file's own <name>_normal, or one generated
   from the image), and whether the lookup ran at all -
   a miss is cached too, so a name no file answers is
   only ever logged and probed once.
   Step 7a adds the emissive map: the file's own
   <name>_emissive when there is one (never generated -
   a glow invented from a photograph's brightness
   would light the wrong windows). */
typedef struct {
    char name[48];
    Texture2D diffuse;
    Texture2D normal;
    Texture2D emissive;
    BOOL hasdiffuse;
    BOOL hasnormal;
    BOOL hasemissive;
    BOOL resolved;
} APPFILETEXTURE;

/* Step 7a: one target of the post chain - a framebuffer
   built by hand through rlgl (the shadow map's shape),
   so its colour texture can be half-float (HDR) where
   the hardware allows and plain 8-bit where it does
   not; target wraps the pieces as a RenderTexture2D so
   BeginTextureMode draws into it like any render
   texture. depth is 0 for the blur targets, which need
   no depth of their own. ready is FALSE once any part
   of the build failed (the caller degrades instead of
   drawing into a broken target). */
typedef struct {
    RenderTexture2D target;
    unsigned int colour;
    unsigned int depth;
    int width;
    int height;
    BOOL ready;
} APPPOSTTARGET;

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

    /* the Upworld doors: after a login, worldlist fills
       worlds/worldcount with the worlds the account owns
       or is a member of, and the Upworld draws one door
       per world; worldselected is the door the selection
       points at and choiceworldid its world. The
       configured worldid preselects the door at first;
       currentworldid is the account's world as last known
       (the config at start, the WELCOME's world after a
       landing, the worldset answer after a choice) and
       wears the gold sphere. Choosing a door runs
       worldset on the login session (choosepending defers
       the blocking call until the frame is drawn, the
       login scene's shape), so the landing that follows
       is the chosen world. Without a list (the config
       fallback has no session to list or set with)
       worldcount stays 0 and the Upworld keeps its single
       configured door, entering as steps 1-8 did. */
    APICLIENTWORLD worlds[APICLIENT_MAXWORLDS];
    int worldcount;
    int worldselected;
    long long choiceworldid;
    long long currentworldid;
    BOOL worldsloaded;
    BOOL choosepending;

    /* step 5: one raylib Model per block (blockmodels runs
       parallel to map->blocks; blockmodelused marks the
       ones that built), and the built-in textures and
       material shaders the map's names resolve to. All GL
       state: built lazily inside APP_RUN, freed before
       CloseWindow (APP_DESTROY only backstops). */
    Model *blockmodels;
    BOOL *blockmodelused;
    BOOL *blockhasnormal;       /* step 6: parallel to blockmodels - the block's material carries a normal map */
    BOOL *blockhasemissive;     /* step 7a: parallel to blockmodels - the block's material carries an emissive map */
    int blockmodelcount;
    Texture2D gfxtextures[WORLDMAPTEXTURE_COUNT];
    Texture2D gfxnormals[WORLDMAPTEXTURE_COUNT]; /* step 6: the generated normal map beside each built-in texture */
    Texture2D gfxemissives[WORLDMAPTEXTURE_COUNT]; /* step 7a: the generated emissive map beside a built-in texture (glass: lit windows); id 0 where a texture has none */

    /* step 6 lighting: the two variants of the one lit
       shader (plain and water), the shadow pass's depth
       shader and its material, the sky shader and its
       model, the lit ground model, the shadow framebuffer
       and its depth texture, and the external-texture
       cache. daylight is this frame's sun/sky answer
       (recomputed per frame from the clock or the space
       sky); lightviewproj and shadowactive are the
       shadow pass's output for the frame. The point-light
       scratch arrays hold the nearest lights
       APP_COLLECTLIGHTS picked for this frame. */
    APPLITSHADER gfxlit;
    APPLITSHADER gfxwater;
    Shader gfxdepth;
    int gfxdepthlightvp;
    Material gfxdepthmaterial;
    Shader gfxsky;
    int gfxskytop;
    int gfxskyhorizon;
    int gfxskysun;
    int gfxskysuncolour;
    int gfxskystar;
    Model gfxskymodel;
    Model gfxgroundmodel;
    BOOL gfxgroundready;
    unsigned int gfxshadowfbo;
    unsigned int gfxshadowdepth;
    BOOL gfxshadowready;
    APPFILETEXTURE gfxfiletextures[APP_MAXFILETEXTURES];
    int gfxfiletexturecount;
    DAYLIGHT daylight;
    Matrix lightviewproj;
    BOOL shadowactive;
    float lightpos[APP_MAXPOINTLIGHTS][3];
    float lightcol[APP_MAXPOINTLIGHTS][3];
    float lightrange[APP_MAXPOINTLIGHTS];
    int lightcount;
    BOOL gfxready;

    /* step 7a post chain: the world scene renders into
       gfxscene (half-float when the hardware completes
       it - gfxscenehdr says which), the bright pass and
       the separable blur ping-pong between gfxblur[0]
       and gfxblur[1] at half size, and gfxcomposite
       blends scene + bloom through the ACES curve onto
       the screen. gfxpostready is the scene target
       standing (the composite runs, with bloom only
       when gfxblurready); when no target completes,
       the world draws direct exactly as step 6 did.
       The fog needs no target: it lives in the lit
       shader and works on both paths. */
    APPPOSTTARGET gfxscene;
    APPPOSTTARGET gfxblur[2];
    BOOL gfxpostready;
    BOOL gfxscenehdr;
    BOOL gfxblurready;
    Shader gfxbrightshader;
    int gfxbrightthreshold;
    Shader gfxblurshader;
    int gfxblurdirection;
    Shader gfxcompositeshader;
    int gfxcompositebloommap;
    int gfxcompositebloomstrength;
    int gfxcompositeexposure;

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
    /* The jump keypress, latched until the next movement
       intent carries it to Axon (the intent goes out on
       Axon's tick, the key is read per frame). */
    BOOL jumplatched;

    /* step 8: the local body that physics.c moves -
       px/py/pz above mirror it after every step, so the
       camera, the scripts and the labels keep reading the
       plain fields. colliders is the frame's scratch list
       of collision boxes, rebuilt by APP_APPLYPHYSICS
       from the map's blocks (or the built-in house) in a
       grow-on-demand buffer. The physics is local only:
       Axon broadcasts the position its own integration
       makes of the intent, so other participants see the
       player at spawn height, unblocked by blocks - see
       physics.h. */
    PHYSICS physics;
    PHYSICSBOX *colliders;
    int collidercapacity;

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
