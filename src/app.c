#define _POSIX_C_SOURCE 199309L

#include "app.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "raylib.h"
#include "raymath.h"
#include "rlgl.h"
#include "log.h"

/* The websocket receive callback carries no user pointer
   (the websocketclient shape Aura and Brains already use),
   so the one running app is kept here for the callback. */
static APP *appcurrent = NULL;

static APPPEER *APP_FINDPEER(APP *v, uint32_t participant)
{
  for(int i = 0; i < APP_MAXPEERS; i++)
  {
    if(v->peers[i].used && v->peers[i].participant == participant)
    {
      return &v->peers[i];
    }
  }
  return NULL;
}

static APPPEER *APP_GETPEER(APP *v, uint32_t participant)
{
  APPPEER *peer = APP_FINDPEER(v, participant);
  if(peer)
  {
    return peer;
  }
  for(int i = 0; i < APP_MAXPEERS; i++)
  {
    if(!v->peers[i].used)
    {
      memset(&v->peers[i], 0, sizeof(APPPEER));
      v->peers[i].used = TRUE;
      v->peers[i].participant = participant;
      return &v->peers[i];
    }
  }
  return NULL;
}

static void APP_REMOVEPEER(APP *v, uint32_t participant)
{
  APPPEER *peer = APP_FINDPEER(v, participant);
  if(peer)
  {
    peer->used = FALSE;
  }
}

static void APP_ADDCHATLINE(APP *v, const char *name, const char *text)
{
  if(v->chatlinecount >= APP_MAXCHATLINES)
  {
    for(int i = 1; i < APP_MAXCHATLINES; i++)
    {
      char line[APP_CHATLINELENGTH];
      snprintf(line, sizeof(line), "%s", v->chatlines[i]);
      snprintf(v->chatlines[i - 1], APP_CHATLINELENGTH, "%s", line);
    }
    v->chatlinecount = APP_MAXCHATLINES - 1;
  }
  snprintf(v->chatlines[v->chatlinecount], APP_CHATLINELENGTH, "%s: %s", name, text);
  v->chatlinecount++;
}

static const char *APP_PEERNAME(APP *v, uint32_t participant, char *fallback, int fallbacksize)
{
  if(participant == v->participant && v->name[0])
  {
    return v->name;
  }
  APPPEER *peer = APP_FINDPEER(v, participant);
  if(peer && peer->name[0])
  {
    return peer->name;
  }
  snprintf(fallback, fallbacksize, "participant %u", participant);
  return fallback;
}

/* Step 1.1 diagnostics: count every received package by
   group, so the debug line can show what Axon actually
   sends while the player walks. PCM is counted here even
   though the dispatch below ignores it until step 2. */
static void APP_COUNTPACKAGE(APP *v, uint16_t type)
{
  switch(type)
  {
    case BUSPACKAGEMT_MOVEMENT:
      v->countmovement++;
      break;
    case BUSPACKAGEMT_CHAT:
      v->countchat++;
      break;
    case BUSPACKAGEMT_PCM:
      v->countpcm++;
      break;
    case BUSPACKAGEMT_WELCOME:
    case BUSPACKAGEMT_ERROR:
    case BUSPACKAGEMT_PRESENCE:
    case BUSPACKAGEMT_SPEAKING:
    case BUSPACKAGEMT_STATE:
    case BUSPACKAGEMT_PING:
    case BUSPACKAGEMT_PONG:
    case BUSPACKAGEMT_RECORDING:
      v->countcontrol++;
      break;
    default:
      v->countother++;
      break;
  }
}

/* One received Axon package, dispatched on its type. The
   websocketclient has already run BUSPACKAGE_VALIDATE over
   it, so the payload shapes may be trusted here. */
static void APP_ONRECEIVE(struct lws *wsi, BUSPACKAGE *bp)
{
  APP *v = appcurrent;
  (void)wsi;
  if(!v || !bp)
  {
    return;
  }

  APP_COUNTPACKAGE(v, bp->type);

  switch(bp->type)
  {
    case BUSPACKAGEMT_WELCOME:
    {
      BUSPACKAGECONTROLWELCOME welcome;
      if(BUSPACKAGE_CONTROLWELCOME(bp, &welcome))
      {
        v->welcomed = TRUE;
        v->participant = welcome.participant;
        v->id = welcome.id;
        snprintf(v->name, sizeof(v->name), "%s", welcome.name);
        v->worldid = welcome.worldid;
        v->currentworldid = welcome.worldid;
        v->canspeak = welcome.canspeak;
        v->canmove = welcome.canmove;
        v->tickrate = welcome.tickrate > 0 ? welcome.tickrate : 10;
        v->px = welcome.spawnx;
        v->py = welcome.spawny;
        v->pz = welcome.spawnz;
        PHYSICS_INIT(&v->physics, v->px, v->py, v->pz);
        v->heading = welcome.spawnheading;
        v->pitch = 0;
        snprintf(v->status, sizeof(v->status), "Welcome to world %lld, %s.", welcome.worldid, welcome.name);
        E("welcome: participant %u in world %lld (speak %d, move %d, tick %d)",
          welcome.participant, welcome.worldid, welcome.canspeak, welcome.canmove, v->tickrate);
        /* The landed world decides the map, not the config:
           the prefetch used config->worldid, so a WELCOME
           for another world means the scene shows the wrong
           world's blocks. Only flag it here - the blocking
           mapget runs in APP_RUN's frame loop, never inside
           this receive callback. */
        if(welcome.worldid > 0 && welcome.worldid != v->mapworldid)
        {
          v->maprefetchpending = TRUE;
        }
      }
      break;
    }

    case BUSPACKAGEMT_ERROR:
    {
      BUSPACKAGECONTROLERROR error;
      if(BUSPACKAGE_CONTROLERROR(bp, &error))
      {
        snprintf(v->status, sizeof(v->status), "Axon refused: %.220s (code %d)", error.message, error.code);
        E("axon error %d: %s", error.code, error.message);
      }
      break;
    }

    case BUSPACKAGEMT_PRESENCE:
    {
      BUSPACKAGECONTROLPRESENCE presence;
      if(BUSPACKAGE_CONTROLPRESENCE(bp, &presence))
      {
        if(presence.joined)
        {
          APPPEER *peer = APP_GETPEER(v, presence.participant);
          if(peer)
          {
            snprintf(peer->name, sizeof(peer->name), "%s", presence.name);
            snprintf(peer->type, sizeof(peer->type), "%s", presence.type);
          }
        }
        else
        {
          APP_REMOVEPEER(v, presence.participant);
        }
      }
      break;
    }

    case BUSPACKAGEMT_SPEAKING:
    {
      BUSPACKAGECONTROLSPEAKING speaking;
      if(BUSPACKAGE_CONTROLSPEAKING(bp, &speaking))
      {
        APPPEER *peer = APP_GETPEER(v, speaking.participant);
        if(peer)
        {
          peer->speaking = speaking.speaking;
        }
      }
      break;
    }

    case BUSPACKAGEMT_MOVEMENT:
    {
      int count = BUSPACKAGE_MOVEMENTCOUNT(bp);
      for(int i = 0; i < count; i++)
      {
        BUSPACKAGEMOVESTATE state;
        if(!BUSPACKAGE_MOVEMENTSTATE(bp, i, &state))
        {
          continue;
        }
        if(state.participant == v->participant)
        {
          continue;
        }
        APPPEER *peer = APP_GETPEER(v, state.participant);
        if(peer)
        {
          peer->px = state.px;
          peer->py = state.py;
          peer->pz = state.pz;
          peer->heading = state.heading;
          peer->state = state.state;
        }
      }
      break;
    }

    case BUSPACKAGEMT_CHAT:
    {
      uint32_t participant = 0;
      const uint8_t *data = NULL;
      uint32_t datalen = 0;
      if(BUSPACKAGE_SPEAKER(bp, &participant, NULL, &data, &datalen))
      {
        char text[384];
        char fallback[64];
        uint32_t copy = datalen < sizeof(text) - 1 ? datalen : (uint32_t)sizeof(text) - 1;
        memcpy(text, data, copy);
        text[copy] = '\0';
        APP_ADDCHATLINE(v, APP_PEERNAME(v, participant, fallback, (int)sizeof(fallback)), text);
      }
      break;
    }

    case BUSPACKAGEMT_PCM:
    {
      /* Axon has already applied this listener's distance
         and room gain to the samples (its APP_SENDPCM), so
         playback takes them exactly as delivered; the
         audio module's per-speaker jitter buffer does the
         rest. */
      uint32_t participant = 0;
      uint32_t sequence = 0;
      const uint8_t *data = NULL;
      uint32_t datalen = 0;
      if(v->audio && BUSPACKAGE_SPEAKER(bp, &participant, &sequence, &data, &datalen))
      {
        int16_t samples[BUSPACKAGE_MAXPAYLOAD / 2];
        memcpy(samples, data, datalen);
        AUDIO_PUSHPCM(v->audio, participant, sequence, samples, (int)(datalen / 2));
      }
      break;
    }

    case BUSPACKAGEMT_ENDSTREAM:
    {
      uint32_t participant = 0;
      if(v->audio && BUSPACKAGE_SPEAKER(bp, &participant, NULL, NULL, NULL))
      {
        AUDIO_ENDSTREAM(v->audio, participant);
      }
      else if(v->audio)
      {
        AUDIO_CLEARPLAYBACK(v->audio);
      }
      break;
    }

    default:
      /* PONG needs no answer. Nothing else is expected
         from Axon. */
      break;
  }
}

/* Splits config->axonurl (ws://host[:port][/path] or wss://)
   into the fields the websocketclient wants. Returns FALSE
   on a shape it cannot read. */
static BOOL APP_PARSEURL(APP *v, int *port, int *usessl)
{
  const char *url = v->config->axonurl;
  const char *rest = NULL;
  *usessl = 0;
  *port = 80;
  if(strncmp(url, "ws://", 5) == 0)
  {
    rest = url + 5;
  }
  else if(strncmp(url, "wss://", 6) == 0)
  {
    rest = url + 6;
    *usessl = 1;
    *port = 443;
  }
  else
  {
    return FALSE;
  }

  const char *slash = strchr(rest, '/');
  const char *colon = strchr(rest, ':');
  size_t hostlen;
  if(colon && (!slash || colon < slash))
  {
    hostlen = (size_t)(colon - rest);
    *port = atoi(colon + 1);
  }
  else if(slash)
  {
    hostlen = (size_t)(slash - rest);
  }
  else
  {
    hostlen = strlen(rest);
  }
  if(hostlen == 0 || hostlen >= sizeof(v->axonhost))
  {
    return FALSE;
  }
  memcpy(v->axonhost, rest, hostlen);
  v->axonhost[hostlen] = '\0';
  snprintf(v->axonpath, sizeof(v->axonpath), "%s", slash ? slash : "/");
  return TRUE;
}

/* Sends what the microphone has captured as PCM packages
   in Axon's chunk shape. While the key is held only whole
   20 ms chunks go out; on release the tail goes too, so
   Axon's STT hears the utterance exactly once, whole. */
static void APP_SENDCAPTURED(APP *v, BOOL wholechunks)
{
  if(!v->audio || !v->client)
  {
    return;
  }
  int16_t samples[BUSPACKAGE_MAXPAYLOAD / 2];
  if(wholechunks)
  {
    while(AUDIO_CAPTUREAVAILABLE(v->audio) >= AUDIO_CAPTURECHUNK)
    {
      int count = AUDIO_READCAPTURE(v->audio, samples, AUDIO_CAPTURECHUNK);
      if(count <= 0 || WEBSOCKETCLIENT_SENDPCM(v->client, samples, count) < 0)
      {
        break;
      }
    }
  }
  else
  {
    int count = 0;
    while((count = AUDIO_READCAPTURE(v->audio, samples, BUSPACKAGE_MAXPAYLOAD / 2)) > 0)
    {
      if(WEBSOCKETCLIENT_SENDPCM(v->client, samples, count) < 0)
      {
        break;
      }
    }
  }
}

static void APP_STARTTALK(APP *v)
{
  if(!v->welcomed || !v->canspeak || !v->client || !v->audiostarted || v->talking)
  {
    return;
  }
  AUDIO_SETTALKING(v->audio, TRUE);
  v->talking = TRUE;
}

static void APP_STOPTALK(APP *v, BOOL sendend)
{
  if(!v->talking)
  {
    return;
  }
  AUDIO_SETTALKING(v->audio, FALSE);
  if(sendend && v->client)
  {
    APP_SENDCAPTURED(v, FALSE);
    WEBSOCKETCLIENT_SENDEND(v->client);
  }
  v->talking = FALSE;
}

/* ---- Step 5: built-in textures, materials, models -----
   A map names a texture and a material; what those names
   mean lives here, in the client, never in map data. The
   textures are generated procedurally below (deterministic
   patterns, the same on every machine, no image files and
   no downloads), and the materials' shaders are the small
   GLSL strings in this file, compiled in - no shader code
   ever arrives from a map. Every block gets its own raylib
   Model, built once when its map lands, so boxes, spheres
   and meshes all draw through the same transform path:
   rotation around the block's centre, then the position
   plus the offset its script drives. */

/* ---- Step 6: one lighting path for every block --------
   Step 5's three small look-shaders (metal, emissive,
   water) become one lit shader here, in two variants
   compiled from a single source: the plain one, and the
   water one (the same lighting, its UV wobble kept).
   Every material draws through it; what separates matte
   from metal from emissive now is per-draw uniforms
   (specular strength/power, an emissive factor), not
   separate programs. The shader reads:
     texture0    the block's diffuse texture (raylib
                 binds it from the material's diffuse map)
     texture2    the block's normal map (the material's
                 normal map; only sampled when the block
                 has one - useNormal says so)
     texture5    the block's emissive map (the material's
                 emission map, step 7a; only sampled when
                 the block has one - useEmissiveMap says
                 so, and APP_LOADLITSHADER points the
                 sampler at unit 5 once, the shadowMap
                 pattern below)
     shadowMap   the sun's shadow map, bound by hand to
                 texture unit APP_SHADOWSLOT before the
                 blocks draw (units 0-2 are raylib's own
                 material slots, so 3 stays free)
   The sun is daylight.c's: direction, colour and
   intensity from the time of day, ambient beside it,
   and up to APP_MAXPOINTLIGHTS block point lights,
   nearest first (APP_COLLECTLIGHTS). Normal mapping
   needs no tangents - the fragment shader rebuilds the
   tangent frame from the position and UV derivatives,
   which works for cubes, spheres and hand-built meshes
   alike. */

#define APP_SHADOWSIZE 2048
#define APP_SHADOWSLOT 3

static const char *APP_GLSLLITVERT =
  "#version 330\n"
  "in vec3 vertexPosition;\n"
  "in vec2 vertexTexCoord;\n"
  "in vec3 vertexNormal;\n"
  "in vec4 vertexColor;\n"
  "uniform mat4 mvp;\n"
  "uniform mat4 matModel;\n"
  "uniform mat4 lightViewProj;\n"
  "out vec2 fragTexCoord;\n"
  "out vec4 fragColor;\n"
  "out vec3 fragNormal;\n"
  "out vec3 fragPosition;\n"
  "out vec4 fragLightPos;\n"
  "void main()\n"
  "{\n"
  "    fragTexCoord = vertexTexCoord;\n"
  "    fragColor = vertexColor;\n"
  "    vec4 world = matModel * vec4(vertexPosition, 1.0);\n"
  "    fragPosition = vec3(world);\n"
  "    fragNormal = normalize(mat3(matModel) * vertexNormal);\n"
  "    fragLightPos = lightViewProj * world;\n"
  "    gl_Position = mvp * vec4(vertexPosition, 1.0);\n"
  "}\n";

/* The lit fragment shader, without its version line:
   APP_GFXENSURE prefixes "#version 330" for the plain
   variant and "#version 330" + "#define WATER 1" for
   the water one.
   Step 7a extends the ending: a block may carry an
   emissive map (texture5 - raylib binds a material's
   emission map to texture unit 5, and APP_LOADLITSHADER
   points this sampler at that unit once), sampled when
   useEmissiveMap says the block has one; the emissive
   uniform is the strength the material's name earns
   (the emissive material burns, a windows map follows
   the night, the rest stay dark). Over the lit and
   glowing whole lies the distance fog: an exp2 curve
   towards fogColour, the sky's horizon colour, so a
   city's far edge dissolves into the sky instead of
   ending - DAYLIGHT_FOGFACTOR in daylight.c is this
   formula's twin, pinned by the suite. */
static const char *APP_GLSLLITFRAG =
  "in vec2 fragTexCoord;\n"
  "in vec4 fragColor;\n"
  "in vec3 fragNormal;\n"
  "in vec3 fragPosition;\n"
  "in vec4 fragLightPos;\n"
  "out vec4 finalColor;\n"
  "uniform sampler2D texture0;\n"
  "uniform sampler2D texture2;\n"
  "uniform sampler2D texture5;\n"
  "uniform sampler2D shadowMap;\n"
  "uniform vec4 colDiffuse;\n"
  "uniform vec3 sunDirection;\n"
  "uniform vec3 sunColour;\n"
  "uniform vec3 ambientColour;\n"
  "uniform vec3 cameraPosition;\n"
  "uniform float shadowEnabled;\n"
  "uniform vec2 shadowTexel;\n"
  "uniform float useNormal;\n"
  "uniform float emissive;\n"
  "uniform float useEmissiveMap;\n"
  "uniform vec3 fogColour;\n"
  "uniform float fogDensity;\n"
  "uniform vec2 specular;\n"
  "uniform vec3 pointPositions[8];\n"
  "uniform vec3 pointColours[8];\n"
  "uniform float pointRanges[8];\n"
  "uniform int pointCount;\n"
  "#ifdef WATER\n"
  "uniform float time;\n"
  "#endif\n"
  "vec3 perturbNormal(vec3 normal, vec3 position, vec2 uv)\n"
  "{\n"
  "    vec3 mapn = texture(texture2, uv).rgb * 2.0 - 1.0;\n"
  "    vec3 q0 = dFdx(position);\n"
  "    vec3 q1 = dFdy(position);\n"
  "    vec2 st0 = dFdx(uv);\n"
  "    vec2 st1 = dFdy(uv);\n"
  "    vec3 s = normalize(q0 * st1.t - q1 * st0.t);\n"
  "    vec3 t = normalize(-q0 * st1.s + q1 * st0.s);\n"
  "    return normalize(mapn.x * s + mapn.y * t + mapn.z * normal);\n"
  "}\n"
  "float shadowFactor(vec3 normal)\n"
  "{\n"
  "    if(shadowEnabled < 0.5) return 1.0;\n"
  "    vec3 proj = fragLightPos.xyz / fragLightPos.w;\n"
  "    proj = proj * 0.5 + 0.5;\n"
  "    if(proj.x < 0.0 || proj.x > 1.0 || proj.y < 0.0 || proj.y > 1.0 || proj.z > 1.0) return 1.0;\n"
  "    float bias = max(0.0016 * (1.0 - dot(normal, sunDirection)), 0.0004);\n"
  "    float sum = 0.0;\n"
  "    for(int x = -1; x <= 1; x++)\n"
  "    {\n"
  "        for(int y = -1; y <= 1; y++)\n"
  "        {\n"
  "            float depth = texture(shadowMap, proj.xy + vec2(float(x), float(y)) * shadowTexel).r;\n"
  "            sum += (proj.z - bias <= depth) ? 1.0 : 0.0;\n"
  "        }\n"
  "    }\n"
  "    return sum / 9.0;\n"
  "}\n"
  "void main()\n"
  "{\n"
  "    vec2 uv = fragTexCoord;\n"
  "#ifdef WATER\n"
  "    uv.x += sin(uv.y * 24.0 + time * 1.4) * 0.02;\n"
  "    uv.y += cos(uv.x * 20.0 + time * 1.1) * 0.02 + time * 0.02;\n"
  "#endif\n"
  "    vec4 base = texture(texture0, uv) * colDiffuse * fragColor;\n"
  "    vec3 normal = normalize(fragNormal);\n"
  "    if(useNormal > 0.5) normal = perturbNormal(normal, fragPosition, uv);\n"
  "    vec3 viewdir = normalize(cameraPosition - fragPosition);\n"
  "    vec3 light = ambientColour;\n"
  "    float diffuse = max(dot(normal, sunDirection), 0.0);\n"
  "    if(diffuse > 0.0)\n"
  "    {\n"
  "        vec3 halfway = normalize(sunDirection + viewdir);\n"
  "        float spec = pow(max(dot(normal, halfway), 0.0), specular.y) * specular.x;\n"
  "        light += sunColour * ((diffuse + spec) * shadowFactor(normal));\n"
  "    }\n"
  "    for(int i = 0; i < 8; i++)\n"
  "    {\n"
  "        if(i >= pointCount) break;\n"
  "        vec3 tolight = pointPositions[i] - fragPosition;\n"
  "        float distance = length(tolight);\n"
  "        float attenuation = clamp(1.0 - distance / pointRanges[i], 0.0, 1.0);\n"
  "        if(attenuation <= 0.0) continue;\n"
  "        attenuation *= attenuation;\n"
  "        float pointdiffuse = max(dot(normal, tolight / max(distance, 0.001)), 0.0);\n"
  "        light += pointColours[i] * (attenuation * pointdiffuse);\n"
  "    }\n"
  "    vec3 lit = base.rgb * light;\n"
  "    vec3 emission = base.rgb;\n"
  "    if(useEmissiveMap > 0.5) emission = texture(texture5, uv).rgb;\n"
  "    vec3 colour = lit + emission * emissive;\n"
  "    if(fogDensity > 0.0)\n"
  "    {\n"
  "        float fogdistance = distance(cameraPosition, fragPosition);\n"
  "        float fogx = fogDensity * fogdistance;\n"
  "        float fogfactor = 1.0 - exp(-fogx * fogx);\n"
  "        colour = mix(colour, fogColour, clamp(fogfactor, 0.0, 1.0));\n"
  "    }\n"
  "    finalColor = vec4(colour, base.a);\n"
  "}\n";

/* The shadow pass's own pair: the vertex shader places
   the block in the sun's view (lightViewProj, the same
   matrix the lit shader receives for its lookup, so the
   two passes can never disagree), and the fragment
   shader writes nothing - the depth attachment is the
   whole output. */
static const char *APP_GLSLDEPTHVERT =
  "#version 330\n"
  "in vec3 vertexPosition;\n"
  "uniform mat4 matModel;\n"
  "uniform mat4 lightViewProj;\n"
  "void main()\n"
  "{\n"
  "    gl_Position = lightViewProj * matModel * vec4(vertexPosition, 1.0);\n"
  "}\n";

static const char *APP_GLSLDEPTHFRAG =
  "#version 330\n"
  "void main()\n"
  "{\n"
  "}\n";

/* The sky: a big sphere around the camera, shaded from
   its own direction - a gradient between the horizon
   and zenith colours daylight.c picked, the sun's disc
   and glow, and a procedural star field (a hash of the
   direction's cell) that starAlpha fades in at night
   and pins full-on for the space sky. */
static const char *APP_GLSLSKYVERT =
  "#version 330\n"
  "in vec3 vertexPosition;\n"
  "uniform mat4 mvp;\n"
  "uniform mat4 matModel;\n"
  "out vec3 fragDirection;\n"
  "void main()\n"
  "{\n"
  "    fragDirection = vertexPosition;\n"
  "    gl_Position = mvp * vec4(vertexPosition, 1.0);\n"
  "}\n";

static const char *APP_GLSLSKYFRAG =
  "#version 330\n"
  "in vec3 fragDirection;\n"
  "out vec4 finalColor;\n"
  "uniform vec3 topColour;\n"
  "uniform vec3 horizonColour;\n"
  "uniform vec3 sunDirection;\n"
  "uniform vec3 sunColour;\n"
  "uniform float starAlpha;\n"
  "float skyHash(vec3 cell)\n"
  "{\n"
  "    return fract(sin(dot(cell, vec3(12.9898, 78.45, 45.164))) * 43758.5453);\n"
  "}\n"
  "void main()\n"
  "{\n"
  "    vec3 dir = normalize(fragDirection);\n"
  "    float h = dir.y;\n"
  "    vec3 colour = mix(topColour, horizonColour, pow(clamp(1.0 - max(h, 0.0), 0.0, 1.0), 2.0));\n"
  "    if(h < 0.0) colour = mix(horizonColour, horizonColour * 0.5, clamp(-h * 3.0, 0.0, 1.0));\n"
  "    float sunamount = max(dot(dir, sunDirection), 0.0);\n"
  "    colour += sunColour * (pow(sunamount, 700.0) * 1.8 + pow(sunamount, 8.0) * 0.15);\n"
  "    if(starAlpha > 0.003)\n"
  "    {\n"
  "        vec3 cell = floor(dir * 160.0);\n"
  "        float star = step(0.9986, skyHash(cell));\n"
  "        vec3 cellpos = fract(dir * 160.0) - 0.5;\n"
  "        float point = smoothstep(0.45, 0.05, length(cellpos));\n"
  "        colour += vec3(0.85, 0.92, 1.0) * (star * point * starAlpha * (0.4 + 0.6 * skyHash(cell + 19.0)));\n"
  "    }\n"
  "    finalColor = vec4(colour, 1.0);\n"
  "}\n";

/* ---- Step 7a: the post chain -------------------------
   The world scene renders into an HDR target; three
   small fullscreen shaders finish the frame. The bright
   pass keeps only what outshines the lit world (the
   emissive material, the lit windows at night, the sun
   disc, a metal glint), the separable blur softens it
   in two half-size targets, and the composite adds the
   glow back and runs the sum through the ACES filmic
   curve - the night-perspective finish step 6's flat
   output lacked. All three share one vertex shader
   (raylib's default fullscreen shape). The labels and
   the HUD never enter the chain: they draw after the
   composite, crisp and unbloomed. */
static const char *APP_GLSLPOSTVERT =
  "#version 330\n"
  "in vec3 vertexPosition;\n"
  "in vec2 vertexTexCoord;\n"
  "in vec4 vertexColor;\n"
  "uniform mat4 mvp;\n"
  "out vec2 fragTexCoord;\n"
  "out vec4 fragColor;\n"
  "void main()\n"
  "{\n"
  "    fragTexCoord = vertexTexCoord;\n"
  "    fragColor = vertexColor;\n"
  "    gl_Position = mvp * vec4(vertexPosition, 1.0);\n"
  "}\n";

static const char *APP_GLSLBRIGHTFRAG =
  "#version 330\n"
  "in vec2 fragTexCoord;\n"
  "in vec4 fragColor;\n"
  "out vec4 finalColor;\n"
  "uniform sampler2D texture0;\n"
  "uniform float threshold;\n"
  "void main()\n"
  "{\n"
  "    vec3 colour = texture(texture0, fragTexCoord).rgb;\n"
  "    float peak = max(colour.r, max(colour.g, colour.b));\n"
  "    float weight = clamp((peak - threshold) / 0.75, 0.0, 1.0);\n"
  "    finalColor = vec4(colour * weight * weight, 1.0);\n"
  "}\n";

static const char *APP_GLSLBLURFRAG =
  "#version 330\n"
  "in vec2 fragTexCoord;\n"
  "in vec4 fragColor;\n"
  "out vec4 finalColor;\n"
  "uniform sampler2D texture0;\n"
  "uniform vec2 direction;\n"
  "void main()\n"
  "{\n"
  "    vec3 sum = texture(texture0, fragTexCoord).rgb * 0.227027;\n"
  "    sum += texture(texture0, fragTexCoord + direction * 1.384615).rgb * 0.3162162;\n"
  "    sum += texture(texture0, fragTexCoord - direction * 1.384615).rgb * 0.3162162;\n"
  "    sum += texture(texture0, fragTexCoord + direction * 3.230769).rgb * 0.0702703;\n"
  "    sum += texture(texture0, fragTexCoord - direction * 3.230769).rgb * 0.0702703;\n"
  "    finalColor = vec4(sum, 1.0);\n"
  "}\n";

static const char *APP_GLSLCOMPOSITEFRAG =
  "#version 330\n"
  "in vec2 fragTexCoord;\n"
  "in vec4 fragColor;\n"
  "out vec4 finalColor;\n"
  "uniform sampler2D texture0;\n"
  "uniform sampler2D bloomTexture;\n"
  "uniform float bloomStrength;\n"
  "uniform float exposure;\n"
  "vec3 aces(vec3 x)\n"
  "{\n"
  "    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);\n"
  "}\n"
  "void main()\n"
  "{\n"
  "    vec3 colour = texture(texture0, fragTexCoord).rgb;\n"
  "    colour += texture(bloomTexture, fragTexCoord).rgb * bloomStrength;\n"
  "    finalColor = vec4(aces(colour * exposure), 1.0);\n"
  "}\n";

/* A tiny deterministic generator for the texture
   patterns: the same seed gives the same texture on every
   machine, so a named texture looks alike everywhere. */
static unsigned int APP_GFXRAND(unsigned int *state)
{
  *state = *state * 1664525u + 1013904223u;
  return (*state >> 16) & 0x7fffu;
}

static Image APP_MAKETEXTURE(int texture)
{
  /* Step 6: 1024x1024, four times step 5's 256 in each
     direction - every pattern below is step 5's drawing
     with its measures scaled by u, so a named texture
     keeps its look and only gains detail. */
  const int size = 1024;
  const int u = size / 256;
  unsigned int seed = 4241u + (unsigned int)texture * 7919u;
  Image image;
  switch(texture)
  {
    case WORLDMAPTEXTURE_BRICK:
    {
      /* mortar first, then offset rows of shaded bricks */
      image = GenImageColor(size, size, (Color){172, 164, 152, 255});
      for(int row = 0; row < 8; row++)
      {
        int offset = (row % 2) * 32 * u;
        for(int col = -1; col < 5; col++)
        {
          unsigned char r = (unsigned char)(146 + APP_GFXRAND(&seed) % 38);
          unsigned char g = (unsigned char)(60 + APP_GFXRAND(&seed) % 20);
          unsigned char b = (unsigned char)(46 + APP_GFXRAND(&seed) % 14);
          ImageDrawRectangle(&image, col * 64 * u + offset + 3 * u, row * 32 * u + 3 * u, 58 * u, 26 * u,
                             (Color){r, g, b, 255});
        }
      }
      break;
    }
    case WORLDMAPTEXTURE_WOOD:
    {
      image = GenImageColor(size, size, (Color){150, 106, 66, 255});
      for(int i = 0; i < 900 * u; i++)
      {
        int x = (int)(APP_GFXRAND(&seed) % (200 * (unsigned)u));
        int y = (int)(APP_GFXRAND(&seed) % (unsigned)size);
        int length = (12 + (int)(APP_GFXRAND(&seed) % 44)) * u;
        Color grain = (APP_GFXRAND(&seed) % 2)
          ? (Color){128, 86, 50, 255} : (Color){168, 124, 82, 255};
        ImageDrawLineV(&image, (Vector2){(float)x, (float)y},
                      (Vector2){(float)(x + length), (float)y}, grain);
      }
      for(int plank = 0; plank <= size; plank += 64 * u)
      {
        ImageDrawRectangle(&image, 0, plank, size, 3 * u, (Color){96, 64, 36, 255});
      }
      break;
    }
    case WORLDMAPTEXTURE_STONE:
    {
      image = GenImageColor(size, size, (Color){118, 118, 114, 255});
      for(int row = 0; row < 4; row++)
      {
        for(int col = 0; col < 4; col++)
        {
          unsigned char shade = (unsigned char)(112 + APP_GFXRAND(&seed) % 36);
          ImageDrawRectangle(&image, col * 64 * u + 2 * u, row * 64 * u + 2 * u, 60 * u, 60 * u,
                             (Color){shade, shade, (unsigned char)(shade - 4), 255});
        }
      }
      for(int i = 0; i < 1500 * u * u; i++)
      {
        int x = (int)(APP_GFXRAND(&seed) % (unsigned)size);
        int y = (int)(APP_GFXRAND(&seed) % (unsigned)size);
        unsigned char shade = (unsigned char)(88 + APP_GFXRAND(&seed) % 70);
        ImageDrawPixel(&image, x, y, (Color){shade, shade, shade, 255});
      }
      break;
    }
    case WORLDMAPTEXTURE_ASPHALT:
    {
      image = GenImageColor(size, size, (Color){54, 54, 58, 255});
      for(int i = 0; i < 4000 * u; i++)
      {
        int x = (int)(APP_GFXRAND(&seed) % (unsigned)(size - 2 * u));
        int y = (int)(APP_GFXRAND(&seed) % (unsigned)(size - 2 * u));
        unsigned char shade = (unsigned char)(84 + APP_GFXRAND(&seed) % 92);
        ImageDrawRectangle(&image, x, y, 2 * u, 2 * u, (Color){shade, shade, shade, 255});
      }
      break;
    }
    case WORLDMAPTEXTURE_GRASS:
    {
      image = GenImageColor(size, size, (Color){84, 138, 60, 255});
      for(int i = 0; i < 3000 * u * u; i++)
      {
        int x = (int)(APP_GFXRAND(&seed) % (unsigned)size);
        int y = (int)(APP_GFXRAND(&seed) % (unsigned)size);
        Color blade = (APP_GFXRAND(&seed) % 2)
          ? (Color){64, 112, 44, 255} : (Color){106, 164, 76, 255};
        ImageDrawPixel(&image, x, y, blade);
      }
      for(int i = 0; i < 500 * u; i++)
      {
        int x = (int)(APP_GFXRAND(&seed) % (unsigned)size);
        int y = (int)(APP_GFXRAND(&seed) % (unsigned)(size - 4 * u));
        ImageDrawLineV(&image, (Vector2){(float)x, (float)y},
                      (Vector2){(float)x, (float)(y + 3 * u)}, (Color){116, 176, 84, 255});
      }
      break;
    }
    case WORLDMAPTEXTURE_GLASS:
    {
      image = GenImageColor(size, size, (Color){168, 204, 222, 255});
      for(int k = -4; k < 9; k++)
      {
        ImageDrawLineV(&image, (Vector2){(float)(k * 48 * u), (float)size},
                      (Vector2){(float)(k * 48 * u + 128 * u), 0.0f}, (Color){226, 242, 248, 255});
        ImageDrawLineV(&image, (Vector2){(float)(k * 48 * u + 16 * u), (float)size},
                      (Vector2){(float)(k * 48 * u + 144 * u), 0.0f}, (Color){196, 226, 238, 255});
      }
      break;
    }
    case WORLDMAPTEXTURE_METAL:
    {
      image = GenImageColor(size, size, (Color){148, 152, 158, 255});
      for(int x = 0; x < size; x++)
      {
        unsigned char shade = (unsigned char)(136 + APP_GFXRAND(&seed) % 30);
        ImageDrawLineV(&image, (Vector2){(float)x, 0.0f},
                      (Vector2){(float)x, (float)size}, (Color){shade, shade, (unsigned char)(shade + 6), 255});
      }
      ImageDrawRectangle(&image, 0, 85 * u, size, 3 * u, (Color){104, 108, 114, 255});
      ImageDrawRectangle(&image, 0, 170 * u, size, 3 * u, (Color){104, 108, 114, 255});
      break;
    }
    default:
      image = GenImageColor(size, size, WHITE);
      break;
  }
  return image;
}

/* Step 6: the normal map that belongs to a diffuse
   image, generated from the image itself - the pixel
   luminance is the height field, and
   COMMONS_NORMALFROMHEIGHT turns it into tangent-space
   normals at the given strength. Dark mortar sinks,
   bright stone stands proud; a photograph used as an
   external texture gets a plausible relief the same
   way. The caller owns the returned image. */
static Image APP_MAKENORMAL(Image diffuse, float strength)
{
  Image normal = GenImageColor(diffuse.width, diffuse.height, (Color){128, 128, 255, 255});
  if(!normal.data || !diffuse.data || diffuse.width <= 0 || diffuse.height <= 0)
  {
    return normal;
  }
  size_t count = (size_t)diffuse.width * (size_t)diffuse.height;
  Color *pixels = LoadImageColors(diffuse);
  float *heights = (float *)malloc(count * sizeof(float));
  unsigned char *rgb = (unsigned char *)malloc(count * 3);
  if(pixels && heights && rgb)
  {
    for(size_t i = 0; i < count; i++)
    {
      heights[i] = (0.299f * (float)pixels[i].r + 0.587f * (float)pixels[i].g
                    + 0.114f * (float)pixels[i].b) / 255.0f;
    }
    COMMONS_NORMALFROMHEIGHT(heights, diffuse.width, diffuse.height, strength, rgb);
    unsigned char *out = (unsigned char *)normal.data;
    for(size_t i = 0; i < count; i++)
    {
      out[i * 4 + 0] = rgb[i * 3 + 0];
      out[i * 4 + 1] = rgb[i * 3 + 1];
      out[i * 4 + 2] = rgb[i * 3 + 2];
      out[i * 4 + 3] = 255;
    }
  }
  free(heights);
  free(rgb);
  if(pixels)
  {
    UnloadImageColors(pixels);
  }
  return normal;
}

/* How deep each built-in texture's relief is carved:
   brick and stone are rough work, glass is nearly
   flat, the rest sit between. */
static const float APP_NORMALSTRENGTH[WORLDMAPTEXTURE_COUNT] = {
  0.0f, /* none */
  2.2f, /* brick */
  0.9f, /* wood */
  1.6f, /* stone */
  1.1f, /* asphalt */
  0.7f, /* grass */
  0.25f, /* glass */
  1.2f  /* metal */
};

/* Step 7a: which built-in textures carry an emissive
   map. Only glass: in the city maps the glass bands ARE
   the towers' windows, so glass's emissive map is a
   grid of window panes, and the frame loop's
   windowglow (daylight.c) decides how many of them
   read as lit. The other textures have no windows to
   light; their emissive slot stays empty and their
   blocks only glow under the emissive material, in
   their own colour, as step 6's did. */
static BOOL APP_HASEMISSIVE(int texture)
{
  return texture == WORLDMAPTEXTURE_GLASS;
}

/* Step 7a: the emissive map that belongs to a built-in
   texture - for glass, a 16x16 grid of window panes
   over black: about half the panes lit warm (an office
   still working), a few lit cool, the rest dark, each
   with its own brightness, drawn with the same
   deterministic generator as the diffuse patterns so
   every machine's city lights the same windows. The
   shader multiplies the whole map by the frame's
   windowglow, so by day the map is multiplied by 0
   and the panes simply are not there. The caller owns
   the returned image. Only call when APP_HASEMISSIVE
   says the texture has one. */
static Image APP_MAKEEMISSIVE(int texture)
{
  const int size = 1024;
  unsigned int seed = 977u + (unsigned int)texture * 613u;
  Image image = GenImageColor(size, size, (Color){0, 0, 0, 255});
  if(texture == WORLDMAPTEXTURE_GLASS)
  {
    const int cell = size / 16;
    const int inset = 5;
    for(int row = 0; row < 16; row++)
    {
      for(int col = 0; col < 16; col++)
      {
        unsigned int roll = APP_GFXRAND(&seed) % 100u;
        Color pane = {0, 0, 0, 255};
        if(roll < 48)
        {
          /* lit warm, each pane its own brightness */
          unsigned int level = 70u + APP_GFXRAND(&seed) % 30u;
          pane = (Color){(unsigned char)(255u * level / 100u),
                         (unsigned char)((168u + APP_GFXRAND(&seed) % 40u) * level / 100u),
                         (unsigned char)((96u + APP_GFXRAND(&seed) % 44u) * level / 100u), 255};
        }
        else if(roll < 55)
        {
          /* lit cool - a screen, a cleaner light */
          unsigned int level = 55u + APP_GFXRAND(&seed) % 25u;
          pane = (Color){(unsigned char)(172u * level / 100u),
                         (unsigned char)(208u * level / 100u),
                         (unsigned char)(255u * level / 100u), 255};
        }
        if(pane.r || pane.g || pane.b)
        {
          ImageDrawRectangle(&image, col * cell + inset, row * cell + inset,
                             cell - 2 * inset, cell - 2 * inset, pane);
        }
      }
    }
  }
  return image;
}

/* ---- Step 6: external textures -----------------------
   A texture name a map uses may also be an image file.
   The lookup runs once per name (the answer, hit or
   miss, is cached in the app's APPFILETEXTURE table)
   and searches, in order:
     1. a `textures` folder beside the config file
     2. a `textures` folder beside the executable
     3. a `textures` folder in the working directory
   In each folder `<name>.png` wins over `<name>.jpg`.
   A file found under a built-in's name OVERRIDES the
   built-in - dropping a real brick photograph in as
   brick.png is the intended way to dress a world up.
   The normal map is `<name>_normal.png|.jpg` in the
   SAME folder the diffuse was found in; without one, a
   normal map is generated from the image itself.
   Images larger than 2048 in a dimension are scaled
   down to fit. The name itself was already validated
   by the map parser (a plain name, never a path), so
   nothing here can be pointed outside these folders. */

/* The three folders the lookup searches, in order.
   out receives up to 3 directory paths ("" entries are
   skipped); returns how many were written. */
static int APP_TEXTUREDIRS(APP *v, char dirs[3][640])
{
  int count = 0;
  /* 1. beside the config file */
  {
    char dir[512] = "";
    const char *path = v->config ? v->config->path : "";
    const char *slash = strrchr(path, '/');
    if(slash && slash != path)
    {
      size_t length = (size_t)(slash - path);
      if(length >= sizeof(dir))
      {
        length = sizeof(dir) - 1;
      }
      memcpy(dir, path, length);
      dir[length] = '\0';
    }
    else if(slash == path)
    {
      snprintf(dir, sizeof(dir), "/");
    }
    else
    {
      snprintf(dir, sizeof(dir), ".");
    }
    snprintf(dirs[count], 640, "%s", dir);
    count++;
  }
  /* 2. beside the executable */
  {
    const char *appdir = GetApplicationDirectory();
    if(appdir && appdir[0])
    {
      snprintf(dirs[count], 640, "%s", appdir);
      count++;
    }
  }
  /* 3. the working directory */
  snprintf(dirs[count], 640, ".");
  count++;
  return count;
}

/* Loads <dir>/textures/<name><ext> as an image, trying
   .png then .jpg. TRUE (and *image filled) on the first
   file that exists AND loads; *path (when given)
   receives the file's path for the log line. */
static BOOL APP_LOADTEXTUREFILE(const char *dir, const char *name, Image *image, char *path, int pathsize)
{
  static const char *const extensions[2] = {".png", ".jpg"};
  for(int i = 0; i < 2; i++)
  {
    char candidate[768];
    snprintf(candidate, sizeof(candidate), "%s/textures/%s%s", dir, name, extensions[i]);
    if(!FileExists(candidate))
    {
      continue;
    }
    Image loaded = LoadImage(candidate);
    if(!loaded.data)
    {
      E("step 6: texture file %s exists but could not be loaded", candidate);
      continue;
    }
    *image = loaded;
    if(path)
    {
      snprintf(path, (size_t)pathsize, "%s", candidate);
    }
    return TRUE;
  }
  return FALSE;
}

/* Runs the external lookup for one cache entry. A found
   file is scaled to fit 2048, uploaded with mipmaps and
   trilinear filtering, and given its normal map - the
   sibling <name>_normal file when there is one, a
   generated one otherwise - and, step 7a, its emissive
   map when a sibling <name>_emissive file exists. A
   miss leaves hasdiffuse FALSE; the caller falls back
   to the built-in of the same name, or to flat colour. */
static void APP_RESOLVEFILETEXTURE(APP *v, APPFILETEXTURE *entry)
{
  entry->resolved = TRUE;
  char dirs[3][640];
  int dircount = APP_TEXTUREDIRS(v, dirs);
  for(int d = 0; d < dircount; d++)
  {
    Image image = {0};
    char path[768] = "";
    if(!APP_LOADTEXTUREFILE(dirs[d], entry->name, &image, path, (int)sizeof(path)))
    {
      continue;
    }
    if(image.width > 2048 || image.height > 2048)
    {
      float scale = 2048.0f / (float)(image.width > image.height ? image.width : image.height);
      int newwidth = (int)((float)image.width * scale);
      int newheight = (int)((float)image.height * scale);
      if(newwidth < 1) newwidth = 1;
      if(newheight < 1) newheight = 1;
      ImageResize(&image, newwidth, newheight);
    }
    /* the normal map: the sibling file first, generated
       from the image when there is none */
    Image normalimage = {0};
    char normalname[64];
    snprintf(normalname, sizeof(normalname), "%s_normal", entry->name);
    BOOL normalfromfile = APP_LOADTEXTUREFILE(dirs[d], normalname, &normalimage, NULL, 0);
    if(!normalfromfile)
    {
      normalimage = APP_MAKENORMAL(image, 1.2f);
    }
    /* step 7a: the emissive map is the sibling
       <name>_emissive file only - unlike the normal
       map it is never generated from the image: a glow
       guessed from a photograph's brightness would
       light the wrong windows. */
    Image emissiveimage = {0};
    char emissivename[64];
    char emissivepath[768] = "";
    snprintf(emissivename, sizeof(emissivename), "%s_emissive", entry->name);
    BOOL emissivefromfile = APP_LOADTEXTUREFILE(dirs[d], emissivename, &emissiveimage,
                                                emissivepath, (int)sizeof(emissivepath));
    entry->diffuse = LoadTextureFromImage(image);
    GenTextureMipmaps(&entry->diffuse);
    SetTextureFilter(entry->diffuse, TEXTURE_FILTER_TRILINEAR);
    entry->hasdiffuse = entry->diffuse.id > 0;
    if(normalimage.data)
    {
      entry->normal = LoadTextureFromImage(normalimage);
      GenTextureMipmaps(&entry->normal);
      SetTextureFilter(entry->normal, TEXTURE_FILTER_TRILINEAR);
      entry->hasnormal = entry->normal.id > 0;
      UnloadImage(normalimage);
    }
    if(emissivefromfile && emissiveimage.data)
    {
      entry->emissive = LoadTextureFromImage(emissiveimage);
      GenTextureMipmaps(&entry->emissive);
      SetTextureFilter(entry->emissive, TEXTURE_FILTER_TRILINEAR);
      entry->hasemissive = entry->emissive.id > 0;
      UnloadImage(emissiveimage);
      if(entry->hasemissive)
      {
        E("step 7a: texture '%s' has an emissive map from file %s", entry->name, emissivepath);
      }
    }
    UnloadImage(image);
    if(entry->hasdiffuse)
    {
      E("step 6: texture '%s' comes from file %s%s", entry->name, path,
        normalfromfile ? " (with its own normal map)" : " (normal map generated)");
      return;
    }
  }
}

/* The cache entry for a texture name, created (and its
   lookup run) on first use. knownbuiltin says the name
   is one of the client's built-ins: a file miss then
   needs no log line (the built-in quietly serves),
   while a miss for a name nothing knows is worth one. */
static APPFILETEXTURE *APP_FINDFILETEXTURE(APP *v, const char *name, BOOL knownbuiltin)
{
  for(int i = 0; i < v->gfxfiletexturecount; i++)
  {
    if(strcmp(v->gfxfiletextures[i].name, name) == 0)
    {
      return &v->gfxfiletextures[i];
    }
  }
  if(v->gfxfiletexturecount >= APP_MAXFILETEXTURES)
  {
    return NULL;
  }
  APPFILETEXTURE *entry = &v->gfxfiletextures[v->gfxfiletexturecount++];
  memset(entry, 0, sizeof(APPFILETEXTURE));
  snprintf(entry->name, sizeof(entry->name), "%s", name);
  APP_RESOLVEFILETEXTURE(v, entry);
  if(!entry->hasdiffuse && !knownbuiltin)
  {
    E("step 6: texture '%s' not found (no built-in and no file in a textures folder) - flat colour", name);
  }
  return entry;
}

/* What a block's texture name resolves to, in order: an
   image file (which also overrides a built-in of the
   same name), then the built-in, then nothing - the
   block draws with its flat colour. *hasnormal says
   whether *normal carries a real normal map;
   *hasemissive (step 7a) the same for *emissive - a
   file's <name>_emissive beside the file's diffuse,
   else the built-in texture's own emissive map. */
static void APP_RESOLVETEXTURE(APP *v, WORLDMAPBLOCK *block,
                               Texture2D *diffuse, Texture2D *normal, BOOL *hasnormal,
                               Texture2D *emissive, BOOL *hasemissive)
{
  *diffuse = (Texture2D){0};
  *normal = (Texture2D){0};
  *hasnormal = FALSE;
  *emissive = (Texture2D){0};
  *hasemissive = FALSE;
  if(!block->texturename[0])
  {
    return;
  }
  APPFILETEXTURE *file = APP_FINDFILETEXTURE(v, block->texturename,
                                             block->texture != WORLDMAPTEXTURE_NONE);
  if(file && file->hasdiffuse)
  {
    *diffuse = file->diffuse;
    if(file->hasnormal)
    {
      *normal = file->normal;
      *hasnormal = TRUE;
    }
    if(file->hasemissive)
    {
      *emissive = file->emissive;
      *hasemissive = TRUE;
    }
    return;
  }
  if(block->texture != WORLDMAPTEXTURE_NONE)
  {
    *diffuse = v->gfxtextures[block->texture];
    *normal = v->gfxnormals[block->texture];
    *hasnormal = TRUE;
    if(v->gfxemissives[block->texture].id > 0)
    {
      *emissive = v->gfxemissives[block->texture];
      *hasemissive = TRUE;
    }
  }
}

/* Compiles one variant of the lit shader and reads out
   every uniform location the frame loop feeds. The
   emissive map's sampler (texture5) is pointed at
   texture unit 5 once, here: raylib binds a material's
   emission map to that unit on every draw, but its
   own location table only fills texture0..2 for a
   custom shader, so the sampler is ours to set - the
   same shape as the shadow map's slot, set per frame
   in APP_SETFRAMEUNIFORMS. */
static void APP_LOADLITSHADER(APPLITSHADER *out, const char *fragmentsource)
{
  memset(out, 0, sizeof(APPLITSHADER));
  out->shader = LoadShaderFromMemory(APP_GLSLLITVERT, fragmentsource);
  out->sundirection = GetShaderLocation(out->shader, "sunDirection");
  out->suncolour = GetShaderLocation(out->shader, "sunColour");
  out->ambientcolour = GetShaderLocation(out->shader, "ambientColour");
  out->cameraposition = GetShaderLocation(out->shader, "cameraPosition");
  out->lightviewproj = GetShaderLocation(out->shader, "lightViewProj");
  out->shadowmap = GetShaderLocation(out->shader, "shadowMap");
  out->shadowtexel = GetShaderLocation(out->shader, "shadowTexel");
  out->shadowenabled = GetShaderLocation(out->shader, "shadowEnabled");
  out->emissive = GetShaderLocation(out->shader, "emissive");
  out->emissivemap = GetShaderLocation(out->shader, "texture5");
  out->useemissivemap = GetShaderLocation(out->shader, "useEmissiveMap");
  out->fogcolour = GetShaderLocation(out->shader, "fogColour");
  out->fogdensity = GetShaderLocation(out->shader, "fogDensity");
  out->specular = GetShaderLocation(out->shader, "specular");
  out->usenormal = GetShaderLocation(out->shader, "useNormal");
  out->pointcount = GetShaderLocation(out->shader, "pointCount");
  out->time = GetShaderLocation(out->shader, "time");
  if(out->emissivemap >= 0)
  {
    int unit = 5; /* MATERIAL_MAP_EMISSION's texture unit */
    SetShaderValue(out->shader, out->emissivemap, &unit, SHADER_UNIFORM_INT);
  }
  for(int i = 0; i < APP_MAXPOINTLIGHTS; i++)
  {
    char name[64];
    snprintf(name, sizeof(name), "pointPositions[%d]", i);
    out->pointpos[i] = GetShaderLocation(out->shader, name);
    snprintf(name, sizeof(name), "pointColours[%d]", i);
    out->pointcol[i] = GetShaderLocation(out->shader, name);
    snprintf(name, sizeof(name), "pointRanges[%d]", i);
    out->pointrange[i] = GetShaderLocation(out->shader, name);
  }
}

/* Step 7a: builds one post-chain target by hand
   through rlgl, the shadow framebuffer's shape, so the
   colour texture can be half-float (HDR) instead of
   the 8 bits LoadRenderTexture would give. hdr asks
   for the half-float format; depth asks for a depth
   texture beside the colour (only the scene target
   needs one). On any failure everything built so far
   is unloaded again and FALSE comes back - the caller
   degrades (8-bit, then no post at all) instead of
   drawing into a broken target. The pieces are also
   wrapped as a RenderTexture2D, so BeginTextureMode
   draws into the target like any render texture. */
static BOOL APP_POSTTARGETCREATE(APPPOSTTARGET *t, int width, int height, BOOL hdr, BOOL depth)
{
  memset(t, 0, sizeof(APPPOSTTARGET));
  t->width = width;
  t->height = height;
  unsigned int fbo = rlLoadFramebuffer();
  if(fbo == 0)
  {
    return FALSE;
  }
  int format = hdr ? RL_PIXELFORMAT_UNCOMPRESSED_R16G16B16A16
                   : RL_PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
  t->colour = rlLoadTexture(NULL, width, height, format, 1);
  if(t->colour == 0)
  {
    rlUnloadFramebuffer(fbo);
    return FALSE;
  }
  Texture2D colourwrap = (Texture2D){t->colour, width, height, 1,
                                     hdr ? PIXELFORMAT_UNCOMPRESSED_R16G16B16A16
                                         : PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
  SetTextureFilter(colourwrap, TEXTURE_FILTER_BILINEAR);
  rlEnableFramebuffer(fbo);
  rlFramebufferAttach(fbo, t->colour, RL_ATTACHMENT_COLOR_CHANNEL0, RL_ATTACHMENT_TEXTURE2D, 0);
  unsigned int depthid = 0;
  if(depth)
  {
    depthid = rlLoadTextureDepth(width, height, false);
    if(depthid > 0)
    {
      rlFramebufferAttach(fbo, depthid, RL_ATTACHMENT_DEPTH, RL_ATTACHMENT_TEXTURE2D, 0);
    }
  }
  BOOL complete = FALSE;
  if(!depth || depthid > 0)
  {
    complete = rlFramebufferComplete(fbo);
  }
  rlDisableFramebuffer();
  if(!complete)
  {
    if(depthid > 0)
    {
      rlUnloadTexture(depthid);
    }
    rlUnloadTexture(t->colour);
    rlUnloadFramebuffer(fbo);
    memset(t, 0, sizeof(APPPOSTTARGET));
    return FALSE;
  }
  t->depth = depthid;
  t->target = (RenderTexture2D){fbo, colourwrap,
                                (Texture2D){depthid, width, height, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8}};
  t->ready = TRUE;
  return TRUE;
}

/* Step 7a: unloads a post target built by
   APP_POSTTARGETCREATE (nothing when it never stood). */
static void APP_POSTTARGETFREE(APPPOSTTARGET *t)
{
  if(t->target.id > 0)
  {
    rlUnloadFramebuffer(t->target.id);
  }
  if(t->colour > 0)
  {
    rlUnloadTexture(t->colour);
  }
  if(t->depth > 0)
  {
    rlUnloadTexture(t->depth);
  }
  memset(t, 0, sizeof(APPPOSTTARGET));
}

/* Builds the built-in textures (with their normal maps)
   and step 6's shaders, sky, ground and shadow map once.
   Needs a window (GL context), so it runs lazily from
   the first model build inside APP_RUN. */
static void APP_GFXENSURE(APP *v)
{
  if(v->gfxready)
  {
    return;
  }
  for(int i = 1; i < WORLDMAPTEXTURE_COUNT; i++)
  {
    Image image = APP_MAKETEXTURE(i);
    v->gfxtextures[i] = LoadTextureFromImage(image);
    GenTextureMipmaps(&v->gfxtextures[i]);
    SetTextureFilter(v->gfxtextures[i], TEXTURE_FILTER_TRILINEAR);
    Image normalimage = APP_MAKENORMAL(image, APP_NORMALSTRENGTH[i]);
    v->gfxnormals[i] = LoadTextureFromImage(normalimage);
    GenTextureMipmaps(&v->gfxnormals[i]);
    SetTextureFilter(v->gfxnormals[i], TEXTURE_FILTER_TRILINEAR);
    UnloadImage(normalimage);
    UnloadImage(image);
    /* step 7a: the emissive map beside the diffuse,
       for the textures that carry one (glass: the lit
       windows) */
    if(APP_HASEMISSIVE(i))
    {
      Image emissiveimage = APP_MAKEEMISSIVE(i);
      v->gfxemissives[i] = LoadTextureFromImage(emissiveimage);
      GenTextureMipmaps(&v->gfxemissives[i]);
      SetTextureFilter(v->gfxemissives[i], TEXTURE_FILTER_TRILINEAR);
      UnloadImage(emissiveimage);
    }
  }

  /* the two lit variants from the one fragment source */
  static char litfragmentsource[8192];
  static char waterfragmentsource[8192];
  snprintf(litfragmentsource, sizeof(litfragmentsource), "#version 330\n%s", APP_GLSLLITFRAG);
  snprintf(waterfragmentsource, sizeof(waterfragmentsource), "#version 330\n#define WATER 1\n%s", APP_GLSLLITFRAG);
  APP_LOADLITSHADER(&v->gfxlit, litfragmentsource);
  APP_LOADLITSHADER(&v->gfxwater, waterfragmentsource);

  v->gfxdepth = LoadShaderFromMemory(APP_GLSLDEPTHVERT, APP_GLSLDEPTHFRAG);
  v->gfxdepthlightvp = GetShaderLocation(v->gfxdepth, "lightViewProj");
  v->gfxdepthmaterial = LoadMaterialDefault();
  v->gfxdepthmaterial.shader = v->gfxdepth;

  v->gfxsky = LoadShaderFromMemory(APP_GLSLSKYVERT, APP_GLSLSKYFRAG);
  v->gfxskytop = GetShaderLocation(v->gfxsky, "topColour");
  v->gfxskyhorizon = GetShaderLocation(v->gfxsky, "horizonColour");
  v->gfxskysun = GetShaderLocation(v->gfxsky, "sunDirection");
  v->gfxskysuncolour = GetShaderLocation(v->gfxsky, "sunColour");
  v->gfxskystar = GetShaderLocation(v->gfxsky, "starAlpha");
  v->gfxskymodel = LoadModelFromMesh(GenMeshSphere(420.0f, 32, 16));
  v->gfxskymodel.materials[0].shader = v->gfxsky;

  v->gfxgroundmodel = LoadModelFromMesh(GenMeshPlane(80.0f, 80.0f, 1, 1));
  v->gfxgroundmodel.materials[0].shader = v->gfxlit.shader;
  v->gfxgroundready = TRUE;

  /* the sun's shadow map: a depth-only framebuffer,
     raylib's own shadowmap-example shape - the depth
     texture hangs on it as the depth attachment, and
     the lit shaders sample it from texture unit
     APP_SHADOWSLOT. When the framebuffer does not
     complete, the world simply keeps no shadows. */
  v->gfxshadowfbo = rlLoadFramebuffer();
  if(v->gfxshadowfbo > 0)
  {
    rlEnableFramebuffer(v->gfxshadowfbo);
    v->gfxshadowdepth = rlLoadTextureDepth(APP_SHADOWSIZE, APP_SHADOWSIZE, false);
    rlFramebufferAttach(v->gfxshadowfbo, v->gfxshadowdepth, RL_ATTACHMENT_DEPTH, RL_ATTACHMENT_TEXTURE2D, 0);
    if(rlFramebufferComplete(v->gfxshadowfbo))
    {
      v->gfxshadowready = TRUE;
    }
    rlDisableFramebuffer();
  }
  if(!v->gfxshadowready)
  {
    E("step 6: shadow map not available - the world runs without shadows");
  }

  /* Step 7a: the post chain. The scene target first -
     half-float (HDR) where the hardware completes it,
     plain 8-bit where it does not, and no chain at all
     where neither completes: the world then draws
     direct, exactly as step 6 did. The blur targets
     follow at half size in the scene's format; without
     them the composite still runs (ACES alone, bloom
     strength 0). Each degradation costs one log line,
     the shadow fallback's shape. */
  {
    int postwidth = GetScreenWidth();
    int postheight = GetScreenHeight();
    if(postwidth > 0 && postheight > 0
       && APP_POSTTARGETCREATE(&v->gfxscene, postwidth, postheight, TRUE, TRUE))
    {
      v->gfxpostready = TRUE;
      v->gfxscenehdr = TRUE;
    }
    else if(postwidth > 0 && postheight > 0
            && APP_POSTTARGETCREATE(&v->gfxscene, postwidth, postheight, FALSE, TRUE))
    {
      v->gfxpostready = TRUE;
      v->gfxscenehdr = FALSE;
      E("step 7a: HDR render target not available - the post chain runs on an 8-bit target (bloom and tone mapping still apply)");
    }
    else
    {
      E("step 7a: no render target available - the world draws direct, without bloom and tone mapping");
    }
    if(v->gfxpostready)
    {
      int blurwidth = postwidth / 2 > 0 ? postwidth / 2 : 1;
      int blurheight = postheight / 2 > 0 ? postheight / 2 : 1;
      if(APP_POSTTARGETCREATE(&v->gfxblur[0], blurwidth, blurheight, v->gfxscenehdr, FALSE)
         && APP_POSTTARGETCREATE(&v->gfxblur[1], blurwidth, blurheight, v->gfxscenehdr, FALSE))
      {
        v->gfxblurready = TRUE;
      }
      else
      {
        APP_POSTTARGETFREE(&v->gfxblur[0]);
        APP_POSTTARGETFREE(&v->gfxblur[1]);
        E("step 7a: bloom targets not available - bloom is off, tone mapping still applies");
      }
      v->gfxbrightshader = LoadShaderFromMemory(APP_GLSLPOSTVERT, APP_GLSLBRIGHTFRAG);
      v->gfxbrightthreshold = GetShaderLocation(v->gfxbrightshader, "threshold");
      v->gfxblurshader = LoadShaderFromMemory(APP_GLSLPOSTVERT, APP_GLSLBLURFRAG);
      v->gfxblurdirection = GetShaderLocation(v->gfxblurshader, "direction");
      v->gfxcompositeshader = LoadShaderFromMemory(APP_GLSLPOSTVERT, APP_GLSLCOMPOSITEFRAG);
      v->gfxcompositebloommap = GetShaderLocation(v->gfxcompositeshader, "bloomTexture");
      v->gfxcompositebloomstrength = GetShaderLocation(v->gfxcompositeshader, "bloomStrength");
      v->gfxcompositeexposure = GetShaderLocation(v->gfxcompositeshader, "exposure");
      if(v->gfxbrightshader.id == 0 || v->gfxblurshader.id == 0 || v->gfxcompositeshader.id == 0)
      {
        APP_POSTTARGETFREE(&v->gfxscene);
        APP_POSTTARGETFREE(&v->gfxblur[0]);
        APP_POSTTARGETFREE(&v->gfxblur[1]);
        v->gfxpostready = FALSE;
        v->gfxblurready = FALSE;
        E("step 7a: a post shader did not compile - the world draws direct, without bloom and tone mapping");
      }
    }
  }

  v->gfxready = TRUE;
  E("step 6: light, shadows, sky and 1024 textures with normal maps ready");
  if(v->gfxpostready)
  {
    E("step 7a: bloom, ACES tone mapping and fog ready (%s scene target)",
      v->gfxscenehdr ? "HDR" : "8-bit");
  }
}

static void APP_GFXFREE(APP *v)
{
  if(!v->gfxready)
  {
    return;
  }
  for(int i = 1; i < WORLDMAPTEXTURE_COUNT; i++)
  {
    UnloadTexture(v->gfxtextures[i]);
    v->gfxtextures[i] = (Texture2D){0};
    UnloadTexture(v->gfxnormals[i]);
    v->gfxnormals[i] = (Texture2D){0};
    if(v->gfxemissives[i].id > 0)
    {
      UnloadTexture(v->gfxemissives[i]);
      v->gfxemissives[i] = (Texture2D){0};
    }
  }
  for(int i = 0; i < v->gfxfiletexturecount; i++)
  {
    if(v->gfxfiletextures[i].hasdiffuse)
    {
      UnloadTexture(v->gfxfiletextures[i].diffuse);
    }
    if(v->gfxfiletextures[i].hasnormal)
    {
      UnloadTexture(v->gfxfiletextures[i].normal);
    }
    if(v->gfxfiletextures[i].hasemissive)
    {
      UnloadTexture(v->gfxfiletextures[i].emissive);
    }
  }
  v->gfxfiletexturecount = 0;
  UnloadShader(v->gfxlit.shader);
  UnloadShader(v->gfxwater.shader);
  UnloadShader(v->gfxsky);
  /* UnloadMaterial also unloads the depth shader it
     carries (it is not the default shader), so gfxdepth
     is deliberately NOT unloaded separately here - that
     would free its locations twice. */
  UnloadMaterial(v->gfxdepthmaterial);
  UnloadModel(v->gfxskymodel);
  UnloadModel(v->gfxgroundmodel);
  v->gfxgroundready = FALSE;
  if(v->gfxshadowfbo > 0)
  {
    rlUnloadFramebuffer(v->gfxshadowfbo);
    v->gfxshadowfbo = 0;
  }
  if(v->gfxshadowdepth > 0)
  {
    rlUnloadTexture(v->gfxshadowdepth);
    v->gfxshadowdepth = 0;
  }
  v->gfxshadowready = FALSE;
  /* step 7a: the post chain's targets and shaders */
  APP_POSTTARGETFREE(&v->gfxscene);
  APP_POSTTARGETFREE(&v->gfxblur[0]);
  APP_POSTTARGETFREE(&v->gfxblur[1]);
  v->gfxpostready = FALSE;
  v->gfxblurready = FALSE;
  if(v->gfxbrightshader.id > 0)
  {
    UnloadShader(v->gfxbrightshader);
    v->gfxbrightshader = (Shader){0};
  }
  if(v->gfxblurshader.id > 0)
  {
    UnloadShader(v->gfxblurshader);
    v->gfxblurshader = (Shader){0};
  }
  if(v->gfxcompositeshader.id > 0)
  {
    UnloadShader(v->gfxcompositeshader);
    v->gfxcompositeshader = (Shader){0};
  }
  v->gfxready = FALSE;
}

static void APP_FREEMODELS(APP *v)
{
  if(v->blockmodels)
  {
    for(int i = 0; i < v->blockmodelcount; i++)
    {
      if(v->blockmodelused && v->blockmodelused[i])
      {
        UnloadModel(v->blockmodels[i]);
      }
    }
    free(v->blockmodels);
    v->blockmodels = NULL;
  }
  free(v->blockmodelused);
  v->blockmodelused = NULL;
  free(v->blockhasnormal);
  v->blockhasnormal = NULL;
  free(v->blockhasemissive);
  v->blockhasemissive = NULL;
  v->blockmodelcount = 0;
}

/* Builds one raylib Model per block of the current map.
   The mesh arrays are COPIED into the model: the map keeps
   its own (worldmap frees them), the model frees its
   copies in UnloadModel, and neither side frees the
   other's. */
static void APP_BUILDMODELS(APP *v)
{
  APP_FREEMODELS(v);
  if(!v->map || v->map->count == 0)
  {
    return;
  }
  APP_GFXENSURE(v);
  v->blockmodels = (Model *)calloc((size_t)v->map->count, sizeof(Model));
  v->blockmodelused = (BOOL *)calloc((size_t)v->map->count, sizeof(BOOL));
  v->blockhasnormal = (BOOL *)calloc((size_t)v->map->count, sizeof(BOOL));
  v->blockhasemissive = (BOOL *)calloc((size_t)v->map->count, sizeof(BOOL));
  if(!v->blockmodels || !v->blockmodelused || !v->blockhasnormal || !v->blockhasemissive)
  {
    APP_FREEMODELS(v);
    return;
  }
  v->blockmodelcount = v->map->count;

  for(int i = 0; i < v->map->count; i++)
  {
    WORLDMAPBLOCK *block = &v->map->blocks[i];
    if(!block->used)
    {
      continue;
    }
    Mesh mesh = {0};
    BOOL built = FALSE;
    if(block->type == WORLDMAPTYPE_BOX)
    {
      mesh = GenMeshCube(block->sx, block->sy, block->sz);
      built = TRUE;
    }
    else if(block->type == WORLDMAPTYPE_SPHERE)
    {
      mesh = GenMeshSphere(block->sx, 16, 16);
      built = TRUE;
    }
    else if(block->type == WORLDMAPTYPE_MESH)
    {
      mesh.vertexCount = block->vertexcount;
      mesh.triangleCount = block->indexcount / 3;
      mesh.vertices = (float *)malloc((size_t)block->vertexcount * 3 * sizeof(float));
      mesh.texcoords = (float *)malloc((size_t)block->vertexcount * 2 * sizeof(float));
      mesh.normals = (float *)malloc((size_t)block->vertexcount * 3 * sizeof(float));
      mesh.indices = (unsigned short *)malloc((size_t)block->indexcount * sizeof(unsigned short));
      /* raylib's shaders multiply the vertex colour into
         every fragment; a hand-built mesh that leaves
         colors NULL reads that attribute as black and
         renders pitch black, whatever its texture and
         diffuse say (step 5.3, Dirk's black Flatiron).
         GenMeshCube/GenMeshSphere fill white colours
         themselves - a copied mesh must do it by hand.
         White, so the block's colour stays the only
         tint; UnloadModel frees it with the rest. */
      mesh.colors = COMMONS_MESHCOLOURS(block->vertexcount);
      if(mesh.vertices && mesh.texcoords && mesh.normals && mesh.colors && mesh.indices)
      {
        memcpy(mesh.vertices, block->vertices, (size_t)block->vertexcount * 3 * sizeof(float));
        memcpy(mesh.texcoords, block->uvs, (size_t)block->vertexcount * 2 * sizeof(float));
        memcpy(mesh.normals, block->normals, (size_t)block->vertexcount * 3 * sizeof(float));
        memcpy(mesh.indices, block->indices, (size_t)block->indexcount * sizeof(unsigned short));
        /* raylib never uploads a hand-built mesh for
           you: the GenMesh* family uploads itself and
           LoadModelFromMesh only wraps the struct, so
           without this call the mesh has no GPU buffers
           and DrawMesh draws nothing at all. (Found live
           2026-12-28: every map mesh invisible - the
           step 5 Flatiron demo included - while boxes
           and spheres, all GenMesh, drew fine. The bug
           was there since step 5; every test since then
           was parser-level and never rendered.) On an
           already-uploaded mesh UploadMesh is a no-op,
           so this is safe on raylib 5.5 and master. */
        UploadMesh(&mesh, false);
        built = TRUE;
      }
      else
      {
        free(mesh.vertices);
        free(mesh.texcoords);
        free(mesh.normals);
        free(mesh.colors);
        free(mesh.indices);
        E("step 5: no memory for mesh '%s'", block->id);
      }
    }
    if(!built)
    {
      continue;
    }
    Model model = LoadModelFromMesh(mesh);
    /* Step 6: the block's texture name resolves through
       APP_RESOLVETEXTURE - an image file first (a file
       overrides the built-in of the same name), then the
       built-in - and carries its normal map into the
       material's normal slot, where raylib binds it to
       texture unit 2 for the lit shader. Step 7a adds
       the emissive map in the emission slot (unit 5)
       the same way. Every material draws through the
       one lit shader now; water keeps its own variant
       for the UV wobble. What separated the materials
       in step 5 (metal's glint, emissive's glow) is
       per-draw uniforms in APP_DRAWMAP. */
    Texture2D diffuse = {0};
    Texture2D normalmap = {0};
    BOOL hasnormal = FALSE;
    Texture2D emissivemap = {0};
    BOOL hasemissive = FALSE;
    APP_RESOLVETEXTURE(v, block, &diffuse, &normalmap, &hasnormal, &emissivemap, &hasemissive);
    if(diffuse.id > 0)
    {
      SetMaterialTexture(&model.materials[0], MATERIAL_MAP_DIFFUSE, diffuse);
    }
    if(hasnormal)
    {
      SetMaterialTexture(&model.materials[0], MATERIAL_MAP_NORMAL, normalmap);
    }
    v->blockhasnormal[i] = hasnormal;
    /* Step 7a: the emissive map rides in the material's
       emission slot; raylib binds it to texture unit 5
       on every draw and the lit shader's texture5
       sampler reads it there (APP_LOADLITSHADER). */
    if(hasemissive)
    {
      SetMaterialTexture(&model.materials[0], MATERIAL_MAP_EMISSION, emissivemap);
    }
    v->blockhasemissive[i] = hasemissive;
    if(block->material == WORLDMAPMATERIAL_WATER)
    {
      model.materials[0].shader = v->gfxwater.shader;
    }
    else
    {
      model.materials[0].shader = v->gfxlit.shader;
    }
    v->blockmodels[i] = model;
    v->blockmodelused[i] = TRUE;
  }
}

/* Step 3: fetch one world's map from the API and build
   the scene's data from it. World entry prefetches the
   configured world before the Axon connection; when the
   WELCOME then lands the player in another world, APP_RUN
   calls this again for that world. Runs on the API
   client's session when there is one (after login) or on
   the Api-Token alone (the config fallback - the API lets
   the token's maintainer read his own worlds' maps). Any
   failure leaves v->map NULL, and the world scene draws
   step 1's built-in house instead; mapstatus carries the
   outcome - and the world actually fetched - to the debug
   line. mapworldid records the attempt either way, so a
   failed refetch is not retried every frame. */
static void APP_FETCHMAP(APP *v, long long worldid)
{
  if(v->scripts)
  {
    SMARTSCRIPTS_DESTROY(v->scripts);
    v->scripts = NULL;
  }
  APP_FREEMODELS(v);
  if(v->map)
  {
    WORLDMAP_DESTROY(v->map);
    v->map = NULL;
  }
  v->mapfromapi = FALSE;
  v->mapworldid = worldid;

  if(!v->api)
  {
    v->api = APICLIENT_CREATE(v->config->apibaseurl, v->config->apikey);
  }
  char *mapjson = NULL;
  if(v->api && APICLIENT_MAPGET(v->api, worldid, &mapjson))
  {
    v->map = WORLDMAP_PARSE(mapjson);
    free(mapjson);
    mapjson = NULL;
    if(v->map)
    {
      v->mapfromapi = TRUE;
      v->scripts = SMARTSCRIPTS_CREATE(v->map);
      APP_BUILDMODELS(v);
      snprintf(v->mapstatus, sizeof(v->mapstatus),
               "map: API - %d blocks (world %lld, version %lld)",
               v->map->count, worldid, v->api->mapversion);
      E("map: world %lld version %lld loaded, %d blocks",
        worldid, v->api->mapversion, v->map->count);
      return;
    }
    E("map: world %lld gave a map that could not be read - built-in map", worldid);
  }
  else if(v->api)
  {
    E("mapget world %lld: code %d (%s) - built-in map",
      worldid, v->api->code, v->api->message);
  }
  snprintf(v->mapstatus, sizeof(v->mapstatus),
           "map: built-in (the API gave no map for world %lld)", worldid);
}

/* The Upworld's doors: the worlds the logged-in
   account owns or is a member of, from the API's
   worldlist, fetched once per login (from
   APP_PERFORMLOGIN, where the session is fresh). The
   account's current world preselects its door when it
   is in the list. Without a session - the config
   fallback - there is nothing to list, and a failed
   call leaves the list empty the same way: the Upworld
   then keeps its single configured door. */
static void APP_FETCHWORLDS(APP *v)
{
  v->worldcount = 0;
  v->worldselected = 0;
  v->choiceworldid = v->config->worldid;
  v->worldsloaded = TRUE;
  if(!v->api || !v->api->sessionid[0])
  {
    return;
  }
  if(!APICLIENT_WORLDLIST(v->api, v->worlds, APICLIENT_MAXWORLDS, &v->worldcount))
  {
    E("worldlist: code %d (%s) - the Upworld keeps the configured world",
      v->api->code, v->api->message);
    v->worldcount = 0;
    return;
  }
  E("worldlist: %d world(s) to choose from", v->worldcount);
  int preselect = APICLIENT_WORLDFINDINDEX(v->worlds, v->worldcount, v->currentworldid);
  if(preselect >= 0)
  {
    v->worldselected = preselect;
  }
  if(v->worldcount > 0)
  {
    v->choiceworldid = v->worlds[v->worldselected].worldid;
  }
}

/* Moves the Upworld selection to a door, wrapping at
   both ends; choiceworldid follows the door. */
static void APP_SELECTWORLD(APP *v, int index)
{
  if(v->worldcount <= 0)
  {
    return;
  }
  if(index < 0)
  {
    index = v->worldcount - 1;
  }
  if(index >= v->worldcount)
  {
    index = 0;
  }
  v->worldselected = index;
  v->choiceworldid = v->worlds[index].worldid;
}

/* The doors' layout, shared by the draw and the mouse
   ray test: a row of doors on the far side of the
   capsule (z = APP_UPWORLDDOORZ, the old single
   doorway's place), spaced APP_UPWORLDDOORSPACING
   apart and centred on x = 0. At most
   APP_UPWORLDDOORVISIBLE doors stand at once; a longer
   world list windows around the selection, the way the
   old text list windowed its rows. Without a world
   list there is exactly one door: the configured
   world's, at the centre. */
#define APP_UPWORLDDOORZ (-3.0f)
#define APP_UPWORLDDOORSPACING 3.6f
#define APP_UPWORLDDOORVISIBLE 9

static int APP_UPWORLDDOORCOUNT(APP *v)
{
  if(v->worldcount <= 0)
  {
    return 1;
  }
  return v->worldcount < APP_UPWORLDDOORVISIBLE ? v->worldcount : APP_UPWORLDDOORVISIBLE;
}

static int APP_UPWORLDDOORFIRST(APP *v)
{
  if(v->worldcount <= APP_UPWORLDDOORVISIBLE)
  {
    return 0;
  }
  int first = v->worldselected - APP_UPWORLDDOORVISIBLE / 2;
  if(first < 0)
  {
    first = 0;
  }
  if(first + APP_UPWORLDDOORVISIBLE > v->worldcount)
  {
    first = v->worldcount - APP_UPWORLDDOORVISIBLE;
  }
  return first;
}

static float APP_UPWORLDDOORX(int slot, int shown)
{
  return ((float)slot - (float)(shown - 1) / 2.0f) * APP_UPWORLDDOORSPACING;
}

/* The world behind door slot `slot` of the ones shown:
   its worldlist index, or -1 for the single configured
   door (which has no list entry). */
static int APP_UPWORLDDOORWORLD(APP *v, int slot)
{
  if(v->worldcount <= 0)
  {
    return -1;
  }
  return APP_UPWORLDDOORFIRST(v) + slot;
}

/* The orbit camera of the Upworld, shared by the draw
   and the mouse ray test so a click hits the door the
   player actually sees. */
static Camera3D APP_UPWORLDCAMERA(APP *v)
{
  Camera3D camera = {0};
  camera.position = (Vector3){sinf(v->upworldyaw) * 6.5f, 2.4f, 3.0f + cosf(v->upworldyaw) * 6.5f};
  camera.target = (Vector3){0.0f, 1.2f, 3.0f};
  camera.up = (Vector3){0.0f, 1.0f, 0.0f};
  camera.fovy = 55.0f;
  camera.projection = CAMERA_PERSPECTIVE;
  return camera;
}

static void APP_ENTERWORLD(APP *v)
{
  if(!v->config->apikey[0] || !v->hellouserid[0])
  {
    snprintf(v->status, sizeof(v->status),
             "There are no credentials for the hello - log in first, or put apikey and userid in subworlds.conf.");
    return;
  }

  /* Prefetch the chosen world: after a door choice the
     account's world was just set to it, so the WELCOME
     normally names this same world; a WELCOME for
     another world flags a refetch for the landed world
     in APP_RUN. */
  v->maprefetchpending = FALSE;
  v->mapworldid = 0;
  APP_FETCHMAP(v, v->choiceworldid);

  int port = 80;
  int usessl = 0;
  if(!APP_PARSEURL(v, &port, &usessl))
  {
    snprintf(v->status, sizeof(v->status), "I cannot read axonurl '%.180s' (ws:// or wss:// expected).", v->config->axonurl);
    return;
  }

  WEBSOCKETCLIENTCONFIG wsconfig;
  memset(&wsconfig, 0, sizeof(wsconfig));
  wsconfig.host = v->axonhost;
  wsconfig.port = port;
  wsconfig.path = v->axonpath;
  wsconfig.use_ssl = usessl;
  wsconfig.apikey = v->config->apikey;
  wsconfig.userid = v->hellouserid;
  wsconfig.user_data = v;
  wsconfig.onreceivefun = APP_ONRECEIVE;

  v->client = WEBSOCKETCLIENT_CREATE(&wsconfig);
  if(!v->client)
  {
    snprintf(v->status, sizeof(v->status), "Connecting to Axon failed.");
    return;
  }

  /* Voice joins the world with the player. A machine
     without a usable microphone/output keeps the world,
     movement and chat; only talking is missing, and the
     status line in the world says so once we are in. */
  if(!v->audio)
  {
    v->audio = AUDIO_CREATE();
  }
  if(v->audio && !v->audiostarted)
  {
    v->audiostarted = AUDIO_START(v->audio);
  }

  v->welcomed = FALSE;
  v->jumplatched = FALSE;
  v->participant = 0;
  v->name[0] = '\0';
  v->servicelastms = 0;
  v->servicemaxms = 0;
  v->countcontrol = 0;
  v->countmovement = 0;
  v->countchat = 0;
  v->countpcm = 0;
  v->countother = 0;
  v->showncontrol = 0;
  v->shownmovement = 0;
  v->shownchat = 0;
  v->shownpcm = 0;
  v->shownother = 0;
  v->countwindow = 0;
  v->disconnects = 0;
  v->wasconnected = FALSE;
  v->chatlinecount = 0;
  v->chatopen = FALSE;
  v->chatinput[0] = '\0';
  memset(v->peers, 0, sizeof(v->peers));
  snprintf(v->status, sizeof(v->status), "Connecting to Axon at %.220s...", v->config->axonurl);
  v->scene = APP_SCENEWORLD;
  DisableCursor();
}

/* Stepping through a door: on the login session, first
   move the account's own world to the chosen one (the
   API's worldset), so userresolve lands the hello that
   follows in the chosen world for real. A refusal keeps
   the player in the Upworld with the API's answer on
   the status line. Without a session - the config
   fallback - there is nothing to set with, and entry is
   the configured world's, exactly as before. Runs from
   APP_RUN after the frame is drawn (choosepending), the
   login call's shape: the worldset call blocks on the
   API's answer. */
static void APP_CHOOSEWORLD(APP *v)
{
  if(v->api && v->api->sessionid[0])
  {
    if(!APICLIENT_WORLDSET(v->api, v->choiceworldid))
    {
      snprintf(v->status, sizeof(v->status),
               "The API refused that world: %.150s (code %d)", v->api->message, v->api->code);
      E("worldset world %lld: code %d (%s)", v->choiceworldid, v->api->code, v->api->message);
      return;
    }
    v->currentworldid = v->choiceworldid;
    E("worldset: your world is now %lld", v->choiceworldid);
  }
  APP_ENTERWORLD(v);
}

static void APP_LEAVEWORLD(APP *v)
{
  APP_STOPTALK(v, TRUE);
  if(v->scripts)
  {
    SMARTSCRIPTS_DESTROY(v->scripts);
    v->scripts = NULL;
  }
  APP_FREEMODELS(v);
  if(v->map)
  {
    WORLDMAP_DESTROY(v->map);
    v->map = NULL;
  }
  v->mapfromapi = FALSE;
  v->mapworldid = 0;
  v->maprefetchpending = FALSE;
  snprintf(v->mapstatus, sizeof(v->mapstatus), "map: built-in (not fetched yet)");
  if(v->audio)
  {
    AUDIO_CLEARPLAYBACK(v->audio);
  }
  if(v->client)
  {
    /* SENDBYE first in words; DESTROY says bye once more
       and then destroys the context without servicing
       it, which Axon tolerates - the socket is already
       on its way down by then. */
    WEBSOCKETCLIENT_SENDBYE(v->client);
    WEBSOCKETCLIENT_DESTROY(v->client);
    v->client = NULL;
  }
  v->welcomed = FALSE;
  v->chatopen = FALSE;
  memset(v->peers, 0, sizeof(v->peers));
  /* Back at the doors: the selection rests on the world
     just left (its WELCOME named it into currentworldid),
     when that world has a door. */
  if(v->worldcount > 0)
  {
    int back = APICLIENT_WORLDFINDINDEX(v->worlds, v->worldcount, v->currentworldid);
    if(back >= 0)
    {
      v->worldselected = back;
      v->choiceworldid = v->currentworldid;
    }
  }
  snprintf(v->status, sizeof(v->status), "Back in the Upworld.");
  v->scene = APP_SCENEUPWORLD;
  EnableCursor();
}

APP *APP_CREATE(CONFIG *config)
{
  APP *v = (APP *)calloc(1, sizeof(APP));
  if(!v)
  {
    return NULL;
  }
  v->config = config;
  v->tickrate = 10;
  v->choiceworldid = config->worldid;
  v->currentworldid = config->worldid;
  /* The step-1 fallback: a config carrying both credentials
     skips the login scene and behaves exactly as before.
     Anything else logs in first (step 2's normal path). */
  if(config->apikey[0] && config->userid[0])
  {
    snprintf(v->hellouserid, sizeof(v->hellouserid), "%s", config->userid);
    v->scene = APP_SCENEUPWORLD;
  }
  else
  {
    v->scene = APP_SCENELOGIN;
    snprintf(v->loginstatus, sizeof(v->loginstatus), "Log in with your normal user account.");
  }
  snprintf(v->mapstatus, sizeof(v->mapstatus), "map: built-in (not fetched yet)");
  appcurrent = v;
  return v;
}

void APP_DESTROY(APP *v)
{
  if(!v)
  {
    return;
  }
  if(v->client)
  {
    WEBSOCKETCLIENT_DESTROY(v->client);
    v->client = NULL;
  }
  if(v->scripts)
  {
    SMARTSCRIPTS_DESTROY(v->scripts);
    v->scripts = NULL;
  }
  APP_FREEMODELS(v);
  APP_GFXFREE(v);
  free(v->colliders);
  v->colliders = NULL;
  v->collidercapacity = 0;
  if(v->map)
  {
    WORLDMAP_DESTROY(v->map);
    v->map = NULL;
  }
  if(v->api)
  {
    APICLIENT_DESTROY(v->api);
    v->api = NULL;
  }
  if(v->audio)
  {
    AUDIO_DESTROY(v->audio);
    v->audio = NULL;
  }
  memset(v->loginpassword, 0, sizeof(v->loginpassword));
  memset(v->hellouserid, 0, sizeof(v->hellouserid));
  if(appcurrent == v)
  {
    appcurrent = NULL;
  }
  free(v);
}

/* ---- the login scene (step 2) ---------------------------- */

/* Runs the login -> useridissue flow. Called from APP_RUN
   after the "Logging in..." frame has been drawn, because the
   API call blocks while it waits for the answer. The
   password field is wiped whatever the outcome; nothing
   from the form is logged. */
static void APP_PERFORMLOGIN(APP *v)
{
  /* The client is kept on the app (v->api), not destroyed:
     its session is what world entry later mapgets with.
     APP_DESTROY wipes and frees it. */
  if(v->api)
  {
    APICLIENT_DESTROY(v->api);
    v->api = NULL;
  }
  APICLIENT *api = APICLIENT_CREATE(v->config->apibaseurl, v->config->apikey);
  v->api = api;
  if(!api)
  {
    snprintf(v->loginstatus, sizeof(v->loginstatus), "Login failed: no memory for the API client.");
    memset(v->loginpassword, 0, sizeof(v->loginpassword));
    return;
  }

  BOOL ok = APICLIENT_LOGIN(api, v->loginemail, v->loginpassword);
  memset(v->loginpassword, 0, sizeof(v->loginpassword));

  if(ok)
  {
    snprintf(v->hellouserid, sizeof(v->hellouserid), "%s", api->userid);
    snprintf(v->status, sizeof(v->status), "Logged in as %.230s.", api->name[0] ? api->name : api->email);
    /* The world choice rides on the fresh session: one
       more blocking call while the login frame is still
       up, then the Upworld opens with the doors ready. */
    APP_FETCHWORLDS(v);
    v->scene = APP_SCENEUPWORLD;
  }
  else if(api->stage == APICLIENT_STAGEUSERIDISSUE && api->code == 1403)
  {
    /* The API source's own rule (token.c): a userid can
       only be issued for a user or clone row, never for a
       maintainer row. Said plainly: */
    snprintf(v->loginstatus, sizeof(v->loginstatus),
             "A maintainer account cannot receive a userid (1403). Log in with your normal user account.");
  }
  else if(api->stage == APICLIENT_STAGELOGIN && api->code == 1401 && !v->config->apikey[0])
  {
    snprintf(v->loginstatus, sizeof(v->loginstatus),
             "The API refuses the login (1401): there is no apikey (app token) in subworlds.conf.");
  }
  else if(api->stage == APICLIENT_STAGELOGIN && api->code == 1401)
  {
    snprintf(v->loginstatus, sizeof(v->loginstatus),
             "Login failed: email address or password is wrong (1401).");
  }
  else if(api->code == -1)
  {
    snprintf(v->loginstatus, sizeof(v->loginstatus),
             "Cannot reach the API at %.150s - is it running there?", v->config->apibaseurl);
  }
  else
  {
    snprintf(v->loginstatus, sizeof(v->loginstatus),
             "Login failed: %.170s (code %d).", api->message, api->code);
  }
}

static void APP_UPDATELOGIN(APP *v)
{
  if(v->loginpending)
  {
    return;
  }

  int width = GetScreenWidth();
  int panelx = width / 2 - 260;
  Vector2 mouse = GetMousePosition();
  if(IsMouseButtonPressed(0))
  {
    if(mouse.x >= panelx && mouse.x <= panelx + 520 && mouse.y >= 250 && mouse.y <= 294)
    {
      v->loginfield = 0;
    }
    else if(mouse.x >= panelx && mouse.x <= panelx + 520 && mouse.y >= 330 && mouse.y <= 374)
    {
      v->loginfield = 1;
    }
    else if(mouse.x >= panelx && mouse.x <= panelx + 520 && mouse.y >= 410 && mouse.y <= 456)
    {
      v->loginpending = TRUE;
      snprintf(v->loginstatus, sizeof(v->loginstatus), "Logging in...");
    }
  }

  char *field = v->loginfield == 0 ? v->loginemail : v->loginpassword;
  size_t fieldsize = v->loginfield == 0 ? sizeof(v->loginemail) : sizeof(v->loginpassword);
  int key = GetCharPressed();
  while(key > 0)
  {
    size_t len = strlen(field);
    if(key >= 32 && key < 127 && len < fieldsize - 1)
    {
      field[len] = (char)key;
      field[len + 1] = '\0';
    }
    key = GetCharPressed();
  }
  if(IsKeyPressed(KEY_BACKSPACE))
  {
    size_t len = strlen(field);
    if(len > 0)
    {
      field[len - 1] = '\0';
    }
  }
  if(IsKeyPressed(KEY_TAB))
  {
    v->loginfield = v->loginfield == 0 ? 1 : 0;
  }
  if(IsKeyPressed(KEY_ENTER))
  {
    if(v->loginfield == 0)
    {
      v->loginfield = 1;
    }
    else
    {
      v->loginpending = TRUE;
      snprintf(v->loginstatus, sizeof(v->loginstatus), "Logging in...");
    }
  }
  if(IsKeyPressed(KEY_ESCAPE))
  {
    v->quit = TRUE;
  }
}

static void APP_DRAWLOGIN(APP *v)
{
  int width = GetScreenWidth();
  int height = GetScreenHeight();
  int panelx = width / 2 - 260;

  ClearBackground((Color){14, 18, 38, 255});

  const char *title = "SUBWORLDS";
  DrawText(title, width / 2 - MeasureText(title, 42) / 2, 70, 42, RAYWHITE);
  const char *sub = "Log in to the Yvonta API";
  DrawText(sub, width / 2 - MeasureText(sub, 22) / 2, 126, 22, LIGHTGRAY);

  DrawText("E-mail", panelx, 222, 20, RAYWHITE);
  DrawRectangle(panelx, 250, 520, 44, v->loginfield == 0 ? (Color){52, 64, 110, 255} : (Color){34, 42, 78, 255});
  char emailline[160];
  snprintf(emailline, sizeof(emailline), "%s%s", v->loginemail, v->loginfield == 0 ? "_" : "");
  DrawText(emailline, panelx + 12, 262, 20, RAYWHITE);

  DrawText("Password", panelx, 302, 20, RAYWHITE);
  DrawRectangle(panelx, 330, 520, 44, v->loginfield == 1 ? (Color){52, 64, 110, 255} : (Color){34, 42, 78, 255});
  char stars[160];
  size_t passwordlen = strlen(v->loginpassword);
  if(passwordlen >= sizeof(stars))
  {
    passwordlen = sizeof(stars) - 1;
  }
  memset(stars, '*', passwordlen);
  stars[passwordlen] = '\0';
  if(v->loginfield == 1)
  {
    size_t len = strlen(stars);
    if(len < sizeof(stars) - 1)
    {
      stars[len] = '_';
      stars[len + 1] = '\0';
    }
  }
  DrawText(stars, panelx + 12, 342, 20, RAYWHITE);

  DrawRectangle(panelx, 410, 520, 46, GOLD);
  const char *button = "Log in";
  DrawText(button, width / 2 - MeasureText(button, 22) / 2, 422, 22, BLACK);

  if(v->loginstatus[0])
  {
    DrawText(v->loginstatus, width / 2 - MeasureText(v->loginstatus, 17) / 2, 486, 17, GOLD);
  }
  const char *hint = "Tab switches field - Enter logs in - Esc closes";
  DrawText(hint, width / 2 - MeasureText(hint, 16) / 2, height - 64, 16, GRAY);
  const char *hint2 = "Use your normal user account; a maintainer account cannot receive a userid.";
  DrawText(hint2, width / 2 - MeasureText(hint2, 16) / 2, height - 38, 16, GRAY);
}

/* ---- the Upworld scene ---------------------------------- */

/* The ray through a screen position, for picking an
   Upworld door with the mouse. raylib renamed this
   function along the way: 5.0 and older call it
   GetMouseRay; 5.5 made GetScreenToWorldRay the real
   name and kept GetMouseRay as a compatibility define;
   the 6.x headers dropped that define, so a call to
   GetMouseRay no longer compiles against the raylib
   vendored on Dirk's machine (found 2026-12-27,
   building the doors - the doors step had only been
   compile-checked against the stub, which declared the
   old name). The version guard calls whichever name
   the headers in front of the compiler provide. */
static Ray APP_SCREENRAY(Vector2 position, Camera3D camera)
{
#if RAYLIB_VERSION_MAJOR > 5 || (RAYLIB_VERSION_MAJOR == 5 && RAYLIB_VERSION_MINOR >= 5)
  return GetScreenToWorldRay(position, camera);
#else
  return GetMouseRay(position, camera);
#endif
}

static void APP_UPDATEUPWORLD(APP *v, float dt)
{
  Vector2 delta = GetMouseDelta();
  v->upworldyaw += delta.x * 0.003f + dt * 0.05f;

  /* The doors: the arrow keys move the selection, and a
     mouse click picks the door under the cursor - a ray
     from the camera through the mouse, tested against
     every shown door's box, nearest hit wins. A click
     on another door selects it; a click on the selected
     door steps through it. Stepping through only flags
     the choice here - the worldset call blocks, so it
     runs after the frame is drawn (APP_RUN), the login
     call's shape. */
  if(v->worldcount > 0)
  {
    if(IsKeyPressed(KEY_RIGHT) || IsKeyPressed(KEY_DOWN))
    {
      APP_SELECTWORLD(v, v->worldselected + 1);
    }
    if(IsKeyPressed(KEY_LEFT) || IsKeyPressed(KEY_UP))
    {
      APP_SELECTWORLD(v, v->worldselected - 1);
    }
  }
  if(IsMouseButtonPressed(0))
  {
    Camera3D camera = APP_UPWORLDCAMERA(v);
    Ray ray = APP_SCREENRAY(GetMousePosition(), camera);
    int shown = APP_UPWORLDDOORCOUNT(v);
    int best = -1;
    float bestdistance = 0.0f;
    for(int slot = 0; slot < shown; slot++)
    {
      float doorx = APP_UPWORLDDOORX(slot, shown);
      BoundingBox box = {{doorx - 1.55f, 0.0f, APP_UPWORLDDOORZ - 0.35f},
                         {doorx + 1.55f, 3.45f, APP_UPWORLDDOORZ + 0.35f}};
      RayCollision hit = GetRayCollisionBox(ray, box);
      if(hit.hit && (best < 0 || hit.distance < bestdistance))
      {
        best = slot;
        bestdistance = hit.distance;
      }
    }
    if(best >= 0)
    {
      int index = APP_UPWORLDDOORWORLD(v, best);
      if(index < 0 || index == v->worldselected)
      {
        v->choosepending = TRUE;
      }
      else
      {
        APP_SELECTWORLD(v, index);
      }
    }
  }

  if(IsKeyPressed(KEY_ENTER))
  {
    v->choosepending = TRUE;
  }
  if(IsKeyPressed(KEY_ESCAPE))
  {
    v->quit = TRUE;
  }
}

static void APP_DRAWUPWORLD(APP *v)
{
  Vector3 self = {0.0f, 0.0f, 3.0f};
  Camera3D camera = APP_UPWORLDCAMERA(v);

  ClearBackground((Color){14, 18, 38, 255});
  BeginMode3D(camera);

  DrawPlane((Vector3){0.0f, 0.0f, 0.0f}, (Vector2){80.0f, 80.0f}, (Color){24, 30, 58, 255});

  /* the player's own capsule, waiting with him */
  DrawCapsule((Vector3){self.x, self.y + 0.25f, self.z}, (Vector3){self.x, self.y + 1.45f, self.z},
              0.35f, 8, 4, SKYBLUE);

  /* the doors: one per world the account may enter (or
     the single configured door without a world list),
     in a row on the far side. The selected door's frame
     is gold and its panel lit; the account's current
     world wears the gold sphere. */
  int shown = APP_UPWORLDDOORCOUNT(v);
  for(int slot = 0; slot < shown; slot++)
  {
    int index = APP_UPWORLDDOORWORLD(v, slot);
    long long doorworldid = index >= 0 ? v->worlds[index].worldid : v->config->worldid;
    BOOL selected = index < 0 || index == v->worldselected;
    float doorx = APP_UPWORLDDOORX(slot, shown);
    Color frame = selected ? GOLD : (Color){120, 130, 170, 255};
    Color panel = selected ? (Color){70, 110, 190, 255} : (Color){40, 55, 95, 255};
    DrawCube((Vector3){doorx - 1.4f, 1.6f, APP_UPWORLDDOORZ}, 0.3f, 3.2f, 0.3f, frame);
    DrawCube((Vector3){doorx + 1.4f, 1.6f, APP_UPWORLDDOORZ}, 0.3f, 3.2f, 0.3f, frame);
    DrawCube((Vector3){doorx, 3.3f, APP_UPWORLDDOORZ}, 3.1f, 0.3f, 0.3f, frame);
    DrawCube((Vector3){doorx, 1.5f, APP_UPWORLDDOORZ}, 2.5f, 3.0f, 0.05f, panel);
    if(doorworldid == v->currentworldid)
    {
      DrawSphere((Vector3){doorx, 4.3f, APP_UPWORLDDOORZ}, 0.35f, GOLD);
    }
  }

  /* quiet far-off spheres: worlds not yet reachable */
  DrawSphere((Vector3){-14.0f, 5.0f, -18.0f}, 1.2f, (Color){90, 100, 150, 255});
  DrawSphere((Vector3){16.0f, 7.0f, -22.0f}, 1.8f, (Color){70, 85, 130, 255});
  DrawSphere((Vector3){8.0f, 3.5f, -30.0f}, 0.9f, (Color){110, 120, 170, 255});

  EndMode3D();

  /* every door's name floats over it - only while the
     door is in front of the camera; behind it the
     projection folds back onto the screen and the label
     would show mirrored (step 5.2). Without a world list
     the single door keeps step 1's label. */
  for(int slot = 0; slot < shown; slot++)
  {
    int index = APP_UPWORLDDOORWORLD(v, slot);
    char label[192];
    BOOL selected;
    if(index >= 0)
    {
      APICLIENTWORLD *world = &v->worlds[index];
      snprintf(label, sizeof(label), "%s - world %lld", world->name[0] ? world->name : "?", world->worldid);
      selected = index == v->worldselected;
    }
    else
    {
      snprintf(label, sizeof(label), "Family home - world %lld", v->config->worldid);
      selected = TRUE;
    }
    Vector3 doorlabel = {APP_UPWORLDDOORX(slot, shown), 4.9f, APP_UPWORLDDOORZ};
    if(COMMONS_POINTINFRONT(camera.position.x, camera.position.y, camera.position.z,
                            camera.target.x, camera.target.y, camera.target.z,
                            doorlabel.x, doorlabel.y, doorlabel.z))
    {
      Vector2 labelpos = GetWorldToScreen(doorlabel, camera);
      int size = selected ? 24 : 20;
      DrawText(label, (int)labelpos.x - MeasureText(label, size) / 2, (int)labelpos.y, size,
               selected ? RAYWHITE : LIGHTGRAY);
    }
  }

  const char *title = "UPWORLD";
  DrawText(title, GetScreenWidth() / 2 - MeasureText(title, 42) / 2, 28, 42, RAYWHITE);
  const char *line1 = "This is the Upworld: your own local menu in 3D. No network, no other people -";
  const char *line2 = "just you, your own capsule, and a door for every world you may enter.";
  DrawText(line1, GetScreenWidth() / 2 - MeasureText(line1, 20) / 2, 84, 20, LIGHTGRAY);
  DrawText(line2, GetScreenWidth() / 2 - MeasureText(line2, 20) / 2, 108, 20, LIGHTGRAY);
  const char *how = v->worldcount > 0
    ? "Click a door to select it - click the selected door, or press Enter, to step through it"
    : "Click the door, or press Enter, to step through it";
  DrawText(how, GetScreenWidth() / 2 - MeasureText(how, 16) / 2, 136, 16, GRAY);

  const char *enter = v->worldcount > 0 ? "Enter - step into the selected world"
                                        : "Enter - step into the family home";
  DrawText(enter, GetScreenWidth() / 2 - MeasureText(enter, 22) / 2, GetScreenHeight() - 64, 22, GOLD);
  const char *esc = "Esc - close";
  DrawText(esc, GetScreenWidth() / 2 - MeasureText(esc, 16) / 2, GetScreenHeight() - 34, 16, GRAY);

  if(v->status[0])
  {
    DrawText(v->status, GetScreenWidth() / 2 - MeasureText(v->status, 18) / 2, GetScreenHeight() - 100, 18, GOLD);
  }
}

/* ---- the world scene ------------------------------------ */

/* ---- step 8: collision boxes and the local body ------ */

/* The built-in house as collision boxes: the same cubes
   APP_DRAWHOME draws (centre + full extents), so the
   fallback world has the same walls to bump into as a
   world that came from a map. The tree crowns are
   spheres there; here they are their bounding boxes,
   like every sphere. */
static const struct { float cx, cy, cz, sx, sy, sz; } APP_HOUSEBOXES[] = {
  {  0.0f, -0.05f,  -8.0f, 11.0f, 0.10f,  9.0f },   /* floor slab */
  {  0.0f,  1.50f, -12.5f, 11.0f, 3.00f,  0.3f },   /* back wall */
  { -5.5f,  1.50f,  -8.0f,  0.3f, 3.00f,  9.0f },   /* left wall */
  {  5.5f,  1.50f,  -8.0f,  0.3f, 3.00f,  9.0f },   /* right wall */
  { -3.05f, 1.50f,  -3.5f,  4.9f, 3.00f,  0.3f },   /* front wall, left of the door */
  {  3.05f, 1.50f,  -3.5f,  4.9f, 3.00f,  0.3f },   /* front wall, right of the door */
  {  0.0f,  2.60f,  -3.5f,  1.2f, 0.80f,  0.3f },   /* lintel over the door gap */
  {  0.0f,  3.25f,  -8.0f, 12.0f, 0.25f, 10.0f },   /* roof slab */
  { -9.0f,  1.00f,  -2.0f,  0.4f, 2.00f,  0.4f },   /* tree trunk */
  { -9.0f,  3.00f,  -2.0f,  2.8f, 2.80f,  2.8f },   /* tree crown (sphere 1.4) */
  { 10.0f,  1.00f, -14.0f,  0.4f, 2.00f,  0.4f },   /* tree trunk */
  { 10.0f,  3.20f, -14.0f,  3.2f, 3.20f,  3.2f }    /* tree crown (sphere 1.6) */
};
#define APP_HOUSEBOXCOUNT ((int)(sizeof(APP_HOUSEBOXES) / sizeof(APP_HOUSEBOXES[0])))

/* Rebuilds the frame's collision boxes into the app's
   scratch buffer: every used block of the map at its
   position plus its script offset - a box block exactly,
   a sphere by its bounding box, a mesh by the bounding
   box of its own vertices (the parser's size only holds
   the extents; the vertices say where the box actually
   sits) - or the built-in house when there is no map.
   Returns the count; 0 also on a failed grow, in which
   case the player is a ghost for a frame rather than
   the client going down. */
static int APP_BUILDCOLLIDERS(APP *v)
{
  int need = v->map ? v->map->count : APP_HOUSEBOXCOUNT;
  if(need > v->collidercapacity)
  {
    PHYSICSBOX *grown = realloc(v->colliders, (size_t)need * sizeof(PHYSICSBOX));
    if(!grown)
    {
      E("physics: no memory for %d collision blocks - the player is a ghost for a frame", need);
      return 0;
    }
    v->colliders = grown;
    v->collidercapacity = need;
  }
  int count = 0;
  if(v->map)
  {
    for(int i = 0; i < v->map->count; i++)
    {
      WORLDMAPBLOCK *block = &v->map->blocks[i];
      if(!block->used)
      {
        continue;
      }
      float cx = block->px + block->offx;
      float cy = block->py + block->offy;
      float cz = block->pz + block->offz;
      PHYSICSBOX *box = &v->colliders[count++];
      if(block->type == WORLDMAPTYPE_SPHERE)
      {
        box->minx = cx - block->sx; box->maxx = cx + block->sx;
        box->miny = cy - block->sx; box->maxy = cy + block->sx;
        box->minz = cz - block->sx; box->maxz = cz + block->sx;
      }
      else if(block->type == WORLDMAPTYPE_MESH && block->vertices && block->vertexcount > 0)
      {
        float minx = block->vertices[0], maxx = block->vertices[0];
        float miny = block->vertices[1], maxy = block->vertices[1];
        float minz = block->vertices[2], maxz = block->vertices[2];
        for(int j = 1; j < block->vertexcount; j++)
        {
          const float *p = block->vertices + (size_t)j * 3;
          if(p[0] < minx) minx = p[0];
          if(p[0] > maxx) maxx = p[0];
          if(p[1] < miny) miny = p[1];
          if(p[1] > maxy) maxy = p[1];
          if(p[2] < minz) minz = p[2];
          if(p[2] > maxz) maxz = p[2];
        }
        box->minx = cx + minx; box->maxx = cx + maxx;
        box->miny = cy + miny; box->maxy = cy + maxy;
        box->minz = cz + minz; box->maxz = cz + maxz;
      }
      else
      {
        box->minx = cx - block->sx * 0.5f; box->maxx = cx + block->sx * 0.5f;
        box->miny = cy - block->sy * 0.5f; box->maxy = cy + block->sy * 0.5f;
        box->minz = cz - block->sz * 0.5f; box->maxz = cz + block->sz * 0.5f;
      }
    }
  }
  else
  {
    for(int i = 0; i < APP_HOUSEBOXCOUNT; i++)
    {
      PHYSICSBOX *box = &v->colliders[count++];
      box->minx = APP_HOUSEBOXES[i].cx - APP_HOUSEBOXES[i].sx * 0.5f;
      box->maxx = APP_HOUSEBOXES[i].cx + APP_HOUSEBOXES[i].sx * 0.5f;
      box->miny = APP_HOUSEBOXES[i].cy - APP_HOUSEBOXES[i].sy * 0.5f;
      box->maxy = APP_HOUSEBOXES[i].cy + APP_HOUSEBOXES[i].sy * 0.5f;
      box->minz = APP_HOUSEBOXES[i].cz - APP_HOUSEBOXES[i].sz * 0.5f;
      box->maxz = APP_HOUSEBOXES[i].cz + APP_HOUSEBOXES[i].sz * 0.5f;
    }
  }
  return count;
}

/* Steps the local body once and mirrors the outcome
   into px/py/pz, where the camera, the scripts and the
   labels read it. The frame time is clamped: physics
   substeps internally, but a half-second hitch should
   still not teleport the player - the intent Axon sees
   is time-shaped the same way. The world floor is
   y = 0, the ground plane the client draws everywhere. */
static void APP_APPLYPHYSICS(APP *v, float wishx, float wishz, BOOL jump, float dt)
{
  if(dt > 0.05f)
  {
    dt = 0.05f;
  }
  if(dt <= 0.0f)
  {
    return;
  }
  int count = APP_BUILDCOLLIDERS(v);
  PHYSICS_STEP(&v->physics, v->colliders, count, 0.0f, wishx, wishz, jump, dt);
  v->px = v->physics.px;
  v->py = v->physics.py;
  v->pz = v->physics.pz;
}

static void APP_UPDATEWORLDINPUT(APP *v, float dt)
{
  Vector2 delta = GetMouseDelta();
  v->heading += delta.x * 0.0025f;
  v->pitch -= delta.y * 0.0025f;
  if(v->pitch > 1.2f) v->pitch = 1.2f;
  if(v->pitch < -1.2f) v->pitch = -1.2f;

  /* Push-to-talk: hold V to stream the microphone as PCM;
     release sends the tail and one ENDSTREAM, which is
     what ends the utterance for Axon's STT. */
  if(IsKeyDown(KEY_V))
  {
    APP_STARTTALK(v);
    if(v->talking)
    {
      APP_SENDCAPTURED(v, TRUE);
    }
  }
  else if(v->talking)
  {
    APP_STOPTALK(v, TRUE);
  }

  /* Step 4: E uses the nearest smart block - the front
     door toggles on it, next to opening on approach. */
  if(v->scripts && IsKeyPressed(KEY_E))
  {
    SMARTSCRIPTS_USE(v->scripts, v->px, v->py, v->pz);
  }

  v->inputx = 0;
  v->inputz = 0;
  if(IsKeyDown(KEY_W)) v->inputz += 1;
  if(IsKeyDown(KEY_S)) v->inputz -= 1;
  if(IsKeyDown(KEY_D)) v->inputx += 1;
  if(IsKeyDown(KEY_A)) v->inputx -= 1;

  BOOL moving = (v->inputx != 0 || v->inputz != 0);
  v->inputstate = !moving ? BUSPACKAGESTATE_IDLE
                  : IsKeyDown(KEY_LEFT_SHIFT) ? BUSPACKAGESTATE_RUN : BUSPACKAGESTATE_WALK;

  /* local prediction with Axon's own numbers (reality.c):
     the intent is normalised, the heading turns it into a
     direction, walk 1.6 m/s and run 4.5 m/s. Step 8: the
     prediction no longer integrates x/z directly - it
     hands physics.c the wished displacement for this
     frame and the body decides how much of it the blocks
     allow, with gravity and jumping on top. Space jumps,
     from the ground only; the key is read here, in the
     scene that also reads WASD, so typing a space in the
     chat never jumps (the chat has its own update). */
  float wishx = 0.0f;
  float wishz = 0.0f;
  if(v->welcomed && v->canmove && moving)
  {
    float inputx = (float)v->inputx;
    float inputz = (float)v->inputz;
    float magnitude = sqrtf(inputx * inputx + inputz * inputz);
    if(magnitude > 1.0f)
    {
      inputx /= magnitude;
      inputz /= magnitude;
      magnitude = 1.0f;
    }
    float maxspeed = (v->inputstate == BUSPACKAGESTATE_RUN) ? 4.5f : 1.6f;
    float forwardx = sinf(v->heading);
    float forwardz = -cosf(v->heading);
    float rightx = cosf(v->heading);
    float rightz = sinf(v->heading);
    float dirx = rightx * inputx + forwardx * inputz;
    float dirz = rightz * inputx + forwardz * inputz;
    wishx = dirx * magnitude * maxspeed * dt;
    wishz = dirz * magnitude * maxspeed * dt;
  }
  if(v->welcomed)
  {
    BOOL jumppressed = IsKeyPressed(KEY_SPACE);
    APP_APPLYPHYSICS(v, wishx, wishz, jumppressed, dt);
    if(jumppressed)
    {
      /* Axon jumps too: the press rides the next intent
         out as its jump flag, so the server's body and
         the local one leave the ground together. */
      v->jumplatched = TRUE;
    }
  }

  /* movement intent goes out on Axon's tick, not per frame */
  if(v->welcomed && v->canmove && v->client)
  {
    v->sendtimer += dt;
    float interval = 1.0f / (float)(v->tickrate > 0 ? v->tickrate : 10);
    if(v->sendtimer >= interval)
    {
      v->sendtimer = 0;
      WEBSOCKETCLIENT_SENDMOVEMENT(v->client, (float)v->inputx, (float)v->inputz,
                                   v->heading, v->inputstate, v->jumplatched);
      v->jumplatched = FALSE;
    }
  }
}

static void APP_UPDATEWORLDCHAT(APP *v)
{
  int key = GetCharPressed();
  while(key > 0)
  {
    size_t len = strlen(v->chatinput);
    if(key >= 32 && key < 127 && len < sizeof(v->chatinput) - 1)
    {
      v->chatinput[len] = (char)key;
      v->chatinput[len + 1] = '\0';
    }
    key = GetCharPressed();
  }
  if(IsKeyPressed(KEY_BACKSPACE))
  {
    size_t len = strlen(v->chatinput);
    if(len > 0)
    {
      v->chatinput[len - 1] = '\0';
    }
  }
  if(IsKeyPressed(KEY_ENTER))
  {
    if(v->chatinput[0] && v->client && v->canspeak)
    {
      char line[256];
      char fallback[64];
      snprintf(line, sizeof(line), "%s", v->chatinput);
      WEBSOCKETCLIENT_SENDCHAT(v->client, line);
      APP_ADDCHATLINE(v, APP_PEERNAME(v, v->participant, fallback, (int)sizeof(fallback)), v->chatinput);
    }
    v->chatinput[0] = '\0';
    v->chatopen = FALSE;
  }
  if(IsKeyPressed(KEY_ESCAPE))
  {
    v->chatinput[0] = '\0';
    v->chatopen = FALSE;
  }
}

static void APP_DRAWHOME(void)
{
  /* step 1's family home: a hardcoded outline of wall boxes
     around (0, -8) - floor slab, three walls, and a front
     wall with a door gap and a lintel. Real maps arrive
     through the API in a later step; this only gives the
     first world a shape to stand in. */
  Color wall = (Color){196, 178, 150, 255};
  Color roof = (Color){140, 70, 50, 255};

  DrawCube((Vector3){0.0f, -0.05f, -8.0f}, 11.0f, 0.1f, 9.0f, (Color){150, 138, 120, 255});
  /* back wall (z = -12.5) and side walls */
  DrawCube((Vector3){0.0f, 1.5f, -12.5f}, 11.0f, 3.0f, 0.3f, wall);
  DrawCube((Vector3){-5.5f, 1.5f, -8.0f}, 0.3f, 3.0f, 9.0f, wall);
  DrawCube((Vector3){5.5f, 1.5f, -8.0f}, 0.3f, 3.0f, 9.0f, wall);
  /* front wall (z = -3.5) with a door gap between x -0.6..0.6 */
  DrawCube((Vector3){-3.05f, 1.5f, -3.5f}, 4.9f, 3.0f, 0.3f, wall);
  DrawCube((Vector3){3.05f, 1.5f, -3.5f}, 4.9f, 3.0f, 0.3f, wall);
  DrawCube((Vector3){0.0f, 2.6f, -3.5f}, 1.2f, 0.8f, 0.3f, wall);
  /* a flat roof slab, slightly overhanging */
  DrawCube((Vector3){0.0f, 3.25f, -8.0f}, 12.0f, 0.25f, 10.0f, roof);

  /* two low-poly trees on the lawn */
  DrawCube((Vector3){-9.0f, 1.0f, -2.0f}, 0.4f, 2.0f, 0.4f, BROWN);
  DrawSphere((Vector3){-9.0f, 3.0f, -2.0f}, 1.4f, DARKGREEN);
  DrawCube((Vector3){10.0f, 1.0f, -14.0f}, 0.4f, 2.0f, 0.4f, BROWN);
  DrawSphere((Vector3){10.0f, 3.2f, -14.0f}, 1.6f, DARKGREEN);
}

/* Step 6: a block's world transform - rotation around
   its own centre, then the position plus the offset its
   script drives. One helper, because the shadow pass
   and the lit pass must place every block at exactly
   the same spot or the shadows would slide off their
   blocks. */
static Matrix APP_BLOCKTRANSFORM(WORLDMAPBLOCK *block, Vector3 *position)
{
  *position = (Vector3){block->px + block->offx, block->py + block->offy, block->pz + block->offz};
  return MatrixMultiply(
    MatrixTranslate(position->x, position->y, position->z),
    MatrixRotateXYZ((Vector3){block->rotx * DEG2RAD, block->roty * DEG2RAD, block->rotz * DEG2RAD}));
}

/* Step 6: picks the APP_MAXPOINTLIGHTS block lights
   that will burn this frame - the nearest lit blocks
   (map `light` field or a script's setLight, intensity
   above 0) to the camera. The winners land in the app's
   scratch arrays with their colour premultiplied by
   intensity, ready for the shader uniforms. */
static void APP_COLLECTLIGHTS(APP *v)
{
  v->lightcount = 0;
  if(!v->map)
  {
    return;
  }
  float camx = v->px;
  float camy = v->py + 1.62f;
  float camz = v->pz;
  float bestdist[APP_MAXPOINTLIGHTS];
  for(int i = 0; i < v->map->count; i++)
  {
    WORLDMAPBLOCK *block = &v->map->blocks[i];
    if(!block->used || !block->haslight || block->lightintensity <= 0.0f)
    {
      continue;
    }
    float lx = block->px + block->offx;
    float ly = block->py + block->offy;
    float lz = block->pz + block->offz;
    float dx = lx - camx;
    float dy = ly - camy;
    float dz = lz - camz;
    float dist2 = dx * dx + dy * dy + dz * dz;
    int count = v->lightcount;
    int place = count;
    for(int j = 0; j < count; j++)
    {
      if(dist2 < bestdist[j])
      {
        place = j;
        break;
      }
    }
    if(place >= APP_MAXPOINTLIGHTS)
    {
      continue; /* not among the nearest, and the array is full */
    }
    int last = count < APP_MAXPOINTLIGHTS ? count : APP_MAXPOINTLIGHTS - 1;
    for(int j = last; j > place; j--)
    {
      bestdist[j] = bestdist[j - 1];
      v->lightpos[j][0] = v->lightpos[j - 1][0];
      v->lightpos[j][1] = v->lightpos[j - 1][1];
      v->lightpos[j][2] = v->lightpos[j - 1][2];
      v->lightcol[j][0] = v->lightcol[j - 1][0];
      v->lightcol[j][1] = v->lightcol[j - 1][1];
      v->lightcol[j][2] = v->lightcol[j - 1][2];
      v->lightrange[j] = v->lightrange[j - 1];
    }
    bestdist[place] = dist2;
    v->lightpos[place][0] = lx;
    v->lightpos[place][1] = ly;
    v->lightpos[place][2] = lz;
    v->lightcol[place][0] = block->lightr * block->lightintensity;
    v->lightcol[place][1] = block->lightg * block->lightintensity;
    v->lightcol[place][2] = block->lightb * block->lightintensity;
    v->lightrange[place] = block->lightrange;
    if(count < APP_MAXPOINTLIGHTS)
    {
      v->lightcount = count + 1;
    }
  }
}

/* Step 6: feeds one lit shader variant everything that
   is the same for every block this frame - the sun and
   ambient from this frame's daylight, the camera, the
   shadow map's matrix and slot, and the point lights
   APP_COLLECTLIGHTS picked.
   Step 7a adds the fog: the sky's horizon colour (the
   colour distant things dissolve into, so the world's
   edge meets the sky seamlessly) and the density - the
   map's own when its `fog` field named one (a negative
   density is its "off", served here as 0), the client
   default when it named none. The space sky's horizon
   is near-black, so fog there is a fall into darkness,
   which is what a horizon on another planet should do. */
static void APP_SETFRAMEUNIFORMS(APP *v, APPLITSHADER *s, float time)
{
  if(s->shader.id == 0)
  {
    return;
  }
  float sundir[3] = {v->daylight.sunx, v->daylight.suny, v->daylight.sunz};
  float suncol[3] = {v->daylight.sunr * v->daylight.sunintensity * 1.15f,
                     v->daylight.sung * v->daylight.sunintensity * 1.15f,
                     v->daylight.sunb * v->daylight.sunintensity * 1.15f};
  float ambient[3] = {v->daylight.ambientr, v->daylight.ambientg, v->daylight.ambientb};
  float fogcol[3] = {v->daylight.skyr / 255.0f, v->daylight.skyg / 255.0f, v->daylight.skyb / 255.0f};
  float fogdensity = APP_FOGDEFAULTDENSITY;
  if(v->map && v->map->fogset)
  {
    fogdensity = v->map->fogdensity > 0.0f ? v->map->fogdensity : 0.0f;
  }
  float camera[3] = {v->px, v->py + 1.62f, v->pz};
  if(s->fogcolour >= 0)
  {
    SetShaderValue(s->shader, s->fogcolour, fogcol, SHADER_UNIFORM_VEC3);
  }
  if(s->fogdensity >= 0)
  {
    SetShaderValue(s->shader, s->fogdensity, &fogdensity, SHADER_UNIFORM_FLOAT);
  }
  if(s->sundirection >= 0)
  {
    SetShaderValue(s->shader, s->sundirection, sundir, SHADER_UNIFORM_VEC3);
  }
  if(s->suncolour >= 0)
  {
    SetShaderValue(s->shader, s->suncolour, suncol, SHADER_UNIFORM_VEC3);
  }
  if(s->ambientcolour >= 0)
  {
    SetShaderValue(s->shader, s->ambientcolour, ambient, SHADER_UNIFORM_VEC3);
  }
  if(s->cameraposition >= 0)
  {
    SetShaderValue(s->shader, s->cameraposition, camera, SHADER_UNIFORM_VEC3);
  }
  if(s->lightviewproj >= 0)
  {
    SetShaderValueMatrix(s->shader, s->lightviewproj, v->lightviewproj);
  }
  if(s->shadowmap >= 0)
  {
    int slot = APP_SHADOWSLOT;
    SetShaderValue(s->shader, s->shadowmap, &slot, SHADER_UNIFORM_INT);
  }
  if(s->shadowtexel >= 0)
  {
    float texel[2] = {1.0f / (float)APP_SHADOWSIZE, 1.0f / (float)APP_SHADOWSIZE};
    SetShaderValue(s->shader, s->shadowtexel, texel, SHADER_UNIFORM_VEC2);
  }
  if(s->shadowenabled >= 0)
  {
    float enabled = (v->shadowactive && v->gfxshadowready) ? 1.0f : 0.0f;
    SetShaderValue(s->shader, s->shadowenabled, &enabled, SHADER_UNIFORM_FLOAT);
  }
  if(s->pointcount >= 0)
  {
    SetShaderValue(s->shader, s->pointcount, &v->lightcount, SHADER_UNIFORM_INT);
  }
  for(int i = 0; i < APP_MAXPOINTLIGHTS; i++)
  {
    if(s->pointpos[i] >= 0)
    {
      SetShaderValue(s->shader, s->pointpos[i], v->lightpos[i], SHADER_UNIFORM_VEC3);
    }
    if(s->pointcol[i] >= 0)
    {
      SetShaderValue(s->shader, s->pointcol[i], v->lightcol[i], SHADER_UNIFORM_VEC3);
    }
    if(s->pointrange[i] >= 0)
    {
      SetShaderValue(s->shader, s->pointrange[i], &v->lightrange[i], SHADER_UNIFORM_FLOAT);
    }
  }
  if(s->time >= 0)
  {
    SetShaderValue(s->shader, s->time, &time, SHADER_UNIFORM_FLOAT);
  }
}

/* Step 6: the shadow pass. Before the world draws, the
   scene's blocks are rendered once from the sun's point
   of view into the shadow framebuffer's depth texture:
   an orthographic box 96 m wide around the player, the
   sun 90 m back along its own direction. The matrix
   that places them (lightviewproj) is the very matrix
   the lit shader looks the depth up with, so cast and
   lookup cannot drift apart. Glass and water blocks do
   not cast - a solid shadow under a glass block would
   be a lie the eye catches at once. At night (or when
   the framebuffer never completed) the pass is skipped
   and shadowactive stays FALSE, which switches the
   lookup off in the shader. Peers and the built-in home
   are not in this pass: only map blocks cast. */
static void APP_RENDERSHADOWS(APP *v)
{
  v->shadowactive = FALSE;
  if(!v->gfxshadowready || !v->map || !v->blockmodels)
  {
    return;
  }
  if(v->daylight.sunintensity <= 0.01f || v->daylight.suny <= 0.02f)
  {
    return;
  }
  Vector3 centre = (Vector3){v->px, v->py, v->pz};
  Vector3 eye = (Vector3){centre.x + v->daylight.sunx * 90.0f,
                          centre.y + v->daylight.suny * 90.0f,
                          centre.z + v->daylight.sunz * 90.0f};
  Matrix view = MatrixLookAt(eye, centre, (Vector3){0.0f, 1.0f, 0.0f});
  Matrix proj = MatrixOrtho(-48.0, 48.0, -48.0, 48.0, 1.0, 200.0);
  v->lightviewproj = MatrixMultiply(view, proj);
  if(v->gfxdepthlightvp >= 0)
  {
    SetShaderValueMatrix(v->gfxdepth, v->gfxdepthlightvp, v->lightviewproj);
  }
  rlEnableFramebuffer(v->gfxshadowfbo);
  rlViewport(0, 0, APP_SHADOWSIZE, APP_SHADOWSIZE);
  rlClearColor(255, 255, 255, 255);
  rlClearScreenBuffers();
  for(int i = 0; i < v->map->count; i++)
  {
    WORLDMAPBLOCK *block = &v->map->blocks[i];
    if(!block->used || !v->blockmodelused || !v->blockmodelused[i])
    {
      continue;
    }
    if(block->material == WORLDMAPMATERIAL_GLASS || block->material == WORLDMAPMATERIAL_WATER)
    {
      continue;
    }
    Vector3 position;
    Matrix transform = APP_BLOCKTRANSFORM(block, &position);
    Model *model = &v->blockmodels[i];
    for(int j = 0; j < model->meshCount; j++)
    {
      DrawMesh(model->meshes[j], v->gfxdepthmaterial, transform);
    }
  }
  rlDisableFramebuffer();
  rlViewport(0, 0, GetScreenWidth(), GetScreenHeight());
  v->shadowactive = TRUE;
}

/* Step 6: the sky itself - the sky shader on a sphere
   that travels with the camera, drawn first inside the
   3D pass with backface culling off (the camera sits
   inside it). The uniforms are this frame's daylight:
   horizon and zenith colours, the sun for its disc and
   glow, and the star strength. */
static void APP_DRAWSKY(APP *v, Camera3D camera)
{
  if(!v->gfxready || v->gfxskymodel.meshCount == 0)
  {
    return;
  }
  float top[3] = {v->daylight.zenithr / 255.0f, v->daylight.zenithg / 255.0f, v->daylight.zenithb / 255.0f};
  float horizon[3] = {v->daylight.skyr / 255.0f, v->daylight.skyg / 255.0f, v->daylight.skyb / 255.0f};
  float sundir[3] = {v->daylight.sunx, v->daylight.suny, v->daylight.sunz};
  float suncol[3] = {v->daylight.sunr * v->daylight.sunintensity,
                     v->daylight.sung * v->daylight.sunintensity,
                     v->daylight.sunb * v->daylight.sunintensity};
  if(v->gfxskytop >= 0)
  {
    SetShaderValue(v->gfxsky, v->gfxskytop, top, SHADER_UNIFORM_VEC3);
  }
  if(v->gfxskyhorizon >= 0)
  {
    SetShaderValue(v->gfxsky, v->gfxskyhorizon, horizon, SHADER_UNIFORM_VEC3);
  }
  if(v->gfxskysun >= 0)
  {
    SetShaderValue(v->gfxsky, v->gfxskysun, sundir, SHADER_UNIFORM_VEC3);
  }
  if(v->gfxskysuncolour >= 0)
  {
    SetShaderValue(v->gfxsky, v->gfxskysuncolour, suncol, SHADER_UNIFORM_VEC3);
  }
  if(v->gfxskystar >= 0)
  {
    SetShaderValue(v->gfxsky, v->gfxskystar, &v->daylight.staralpha, SHADER_UNIFORM_FLOAT);
  }
  Matrix transform = MatrixTranslate(camera.position.x, camera.position.y, camera.position.z);
  rlDisableBackfaceCulling();
  for(int j = 0; j < v->gfxskymodel.meshCount; j++)
  {
    DrawMesh(v->gfxskymodel.meshes[j],
             v->gfxskymodel.materials[v->gfxskymodel.meshMaterial[j]], transform);
  }
  rlEnableBackfaceCulling();
}

/* Step 3: the world as data. Every block of the API map
   is drawn at its map position plus the offset its script
   drives (the front door slides on its offset); colour is
   the block's current colour, which a script may have
   changed. Labels are drawn with the name labels after
   EndMode3D, in APP_DRAWWORLD.
   Step 5: each block draws through its own Model (built
   in APP_BUILDMODELS), with the block's rotation around
   its centre, its named texture as the material's
   diffuse map and its named material's shader; the
   block's colour tints the material, exactly the way
   DrawModel's tint works - set as the diffuse colour,
   then DrawMesh under the block's transform. Glass and
   water draw with their own alpha (about 0.35 and 0.8),
   whatever the map's colour alpha says. A block whose
   model could not be built falls back to the plain
   DrawCube/DrawSphere of steps 1-4; a mesh without a
   model draws nothing.
   Step 6: the models all draw through the one lit
   shader (APP_DRAWWORLD has already fed it the frame's
   sun, ambient, shadow and point lights); what differs
   per block is set here, per draw - the emissive
   strength, the specular pair for the block's material,
   and whether its material carries a normal map.
   Step 7a: the emissive strength is the material's own
   (see the draw below), and a block whose material
   carries an emissive map says so with the matching
   switch, the normal map's shape. */
static void APP_DRAWMAP(APP *v)
{
  for(int i = 0; i < v->map->count; i++)
  {
    WORLDMAPBLOCK *block = &v->map->blocks[i];
    if(!block->used)
    {
      continue;
    }
    Vector3 position;
    Matrix transform = APP_BLOCKTRANSFORM(block, &position);
    Color colour = (Color){(unsigned char)block->r, (unsigned char)block->g,
                           (unsigned char)block->b, (unsigned char)block->a};
    if(block->material == WORLDMAPMATERIAL_GLASS)
    {
      colour.a = 89; /* about 0.35, the glass look */
    }
    else if(block->material == WORLDMAPMATERIAL_WATER && colour.a > 204)
    {
      colour.a = 204; /* about 0.8, the water look */
    }

    if(v->blockmodels && i < v->blockmodelcount && v->blockmodelused && v->blockmodelused[i])
    {
      Model *model = &v->blockmodels[i];
      if(v->gfxready)
      {
        APPLITSHADER *s = block->material == WORLDMAPMATERIAL_WATER ? &v->gfxwater : &v->gfxlit;
        /* Step 7a: the emissive strength is the material
           name's, as the specular pair below is: the
           emissive material burns at full strength in
           its own colour (its map, when it carries one,
           is the glow's picture); any other material
           only glows through an emissive map it carries
           - the lit windows - at the frame's windowglow,
           which daylight.c drives from the time of day,
           so a city's glass is dark at noon and lit at
           midnight without the map saying a word. */
        float emissive = 0.0f;
        if(block->material == WORLDMAPMATERIAL_EMISSIVE)
        {
          emissive = 1.35f;
        }
        else if(v->blockhasemissive && v->blockhasemissive[i])
        {
          emissive = v->daylight.windowglow;
        }
        float specular[2] = {0.12f, 24.0f}; /* matte */
        if(block->material == WORLDMAPMATERIAL_METAL)
        {
          specular[0] = 0.85f;
          specular[1] = 64.0f;
        }
        else if(block->material == WORLDMAPMATERIAL_GLASS)
        {
          specular[0] = 0.7f;
          specular[1] = 48.0f;
        }
        else if(block->material == WORLDMAPMATERIAL_WATER)
        {
          specular[0] = 0.55f;
          specular[1] = 90.0f;
        }
        else if(block->material == WORLDMAPMATERIAL_EMISSIVE)
        {
          specular[0] = 0.0f;
          specular[1] = 1.0f;
        }
        float usenormal = (v->blockhasnormal && v->blockhasnormal[i]) ? 1.0f : 0.0f;
        float useemissivemap = (v->blockhasemissive && v->blockhasemissive[i]) ? 1.0f : 0.0f;
        if(s->emissive >= 0)
        {
          SetShaderValue(s->shader, s->emissive, &emissive, SHADER_UNIFORM_FLOAT);
        }
        if(s->useemissivemap >= 0)
        {
          SetShaderValue(s->shader, s->useemissivemap, &useemissivemap, SHADER_UNIFORM_FLOAT);
        }
        if(s->specular >= 0)
        {
          SetShaderValue(s->shader, s->specular, specular, SHADER_UNIFORM_VEC2);
        }
        if(s->usenormal >= 0)
        {
          SetShaderValue(s->shader, s->usenormal, &usenormal, SHADER_UNIFORM_FLOAT);
        }
      }
      for(int j = 0; j < model->meshCount; j++)
      {
        Material *material = &model->materials[model->meshMaterial[j]];
        material->maps[MATERIAL_MAP_DIFFUSE].color = colour;
        DrawMesh(model->meshes[j], *material, transform);
      }
      continue;
    }

    if(block->type == WORLDMAPTYPE_SPHERE)
    {
      DrawSphere(position, block->sx, colour);
    }
    else if(block->type == WORLDMAPTYPE_BOX)
    {
      DrawCube(position, block->sx, block->sy, block->sz, colour);
    }
  }
}

/* The DrawGrid(80, 1.0f) grid at a chosen height.
   raylib's own DrawGrid is nailed to y=0 - it takes no
   centre or height - so the lowered ground of step 5.4
   draws the same lines by hand: one line per metre
   over the same 80x80 field, the same greys (the
   centre lines at 0.5, the rest at 0.75). */
static void APP_DRAWGRIDAT(float y)
{
  for(int i = -40; i <= 40; i++)
  {
    Color colour = (i == 0) ? (Color){128, 128, 128, 255} : (Color){191, 191, 191, 255};
    DrawLine3D((Vector3){(float)i, y, -40.0f}, (Vector3){(float)i, y, 40.0f}, colour);
    DrawLine3D((Vector3){-40.0f, y, (float)i}, (Vector3){40.0f, y, (float)i}, colour);
  }
}

/* Step 7a: the post chain's screen half. The scene is
   already drawn (into gfxscene's target, by
   APP_DRAWWORLD); here the bright pass lifts what
   outshines the lit world into the first blur target
   (downsampled to half size in the same draw), the
   separable blur ping-pongs it - twice across, twice
   down, the second pair at double radius - and the
   composite lays scene + glow on the screen through
   the ACES curve. The bloom texture rides texture
   unit 1 for the composite, bound by hand the way the
   shadow map rides its unit for the lit shader. When
   the blur targets never stood, the composite still
   runs with the bloom strength at 0: ACES alone. */
static void APP_POSTCOMPOSITE(APP *v)
{
  Texture2D scene = v->gfxscene.target.texture;
  Rectangle scenesource = (Rectangle){0.0f, 0.0f, (float)v->gfxscene.width, -(float)v->gfxscene.height};
  if(v->gfxblurready)
  {
    Rectangle blursource = (Rectangle){0.0f, 0.0f, (float)v->gfxblur[0].width, -(float)v->gfxblur[0].height};
    Rectangle blurdest = (Rectangle){0.0f, 0.0f, (float)v->gfxblur[0].width, (float)v->gfxblur[0].height};
    float threshold = 1.25f;
    BeginTextureMode(v->gfxblur[0].target);
    BeginShaderMode(v->gfxbrightshader);
    if(v->gfxbrightthreshold >= 0)
    {
      SetShaderValue(v->gfxbrightshader, v->gfxbrightthreshold, &threshold, SHADER_UNIFORM_FLOAT);
    }
    DrawTexturePro(scene, scenesource, blurdest, (Vector2){0.0f, 0.0f}, 0.0f, WHITE);
    EndShaderMode();
    EndTextureMode();
    for(int pass = 0; pass < 2; pass++)
    {
      float radius = pass == 0 ? 1.0f : 2.0f;
      float horizontal[2] = {radius / (float)v->gfxblur[0].width, 0.0f};
      float vertical[2] = {0.0f, radius / (float)v->gfxblur[0].height};
      BeginTextureMode(v->gfxblur[1].target);
      BeginShaderMode(v->gfxblurshader);
      if(v->gfxblurdirection >= 0)
      {
        SetShaderValue(v->gfxblurshader, v->gfxblurdirection, horizontal, SHADER_UNIFORM_VEC2);
      }
      DrawTexturePro(v->gfxblur[0].target.texture, blursource, blurdest, (Vector2){0.0f, 0.0f}, 0.0f, WHITE);
      EndShaderMode();
      EndTextureMode();
      BeginTextureMode(v->gfxblur[0].target);
      BeginShaderMode(v->gfxblurshader);
      if(v->gfxblurdirection >= 0)
      {
        SetShaderValue(v->gfxblurshader, v->gfxblurdirection, vertical, SHADER_UNIFORM_VEC2);
      }
      DrawTexturePro(v->gfxblur[1].target.texture, blursource, blurdest, (Vector2){0.0f, 0.0f}, 0.0f, WHITE);
      EndShaderMode();
      EndTextureMode();
    }
  }
  float bloomstrength = v->gfxblurready ? 0.65f : 0.0f;
  float exposure = 1.15f;
  BeginShaderMode(v->gfxcompositeshader);
  if(v->gfxcompositebloommap >= 0)
  {
    int unit = 1;
    SetShaderValue(v->gfxcompositeshader, v->gfxcompositebloommap, &unit, SHADER_UNIFORM_INT);
  }
  if(v->gfxcompositebloomstrength >= 0)
  {
    SetShaderValue(v->gfxcompositeshader, v->gfxcompositebloomstrength, &bloomstrength, SHADER_UNIFORM_FLOAT);
  }
  if(v->gfxcompositeexposure >= 0)
  {
    SetShaderValue(v->gfxcompositeshader, v->gfxcompositeexposure, &exposure, SHADER_UNIFORM_FLOAT);
  }
  if(v->gfxblurready)
  {
    rlActiveTextureSlot(1);
    rlEnableTexture(v->gfxblur[0].colour);
    rlActiveTextureSlot(0);
  }
  DrawTexturePro(scene, scenesource,
                 (Rectangle){0.0f, 0.0f, (float)GetScreenWidth(), (float)GetScreenHeight()},
                 (Vector2){0.0f, 0.0f}, 0.0f, WHITE);
  EndShaderMode();
  if(v->gfxblurready)
  {
    rlActiveTextureSlot(1);
    rlEnableTexture(0);
    rlActiveTextureSlot(0);
  }
}

static void APP_DRAWWORLD(APP *v)
{
  float cosheading = cosf(v->pitch);
  Vector3 forward = {sinf(v->heading) * cosheading, sinf(v->pitch), -cosf(v->heading) * cosheading};
  Camera3D camera = {0};
  camera.position = (Vector3){v->px, v->py + 1.62f, v->pz};
  camera.target = (Vector3){v->px + forward.x, v->py + 1.62f + forward.y, v->pz + forward.z};
  camera.up = (Vector3){0.0f, 1.0f, 0.0f};
  camera.fovy = 65.0f;
  camera.projection = CAMERA_PERSPECTIVE;

  /* Step 6: this frame's daylight. The map's sky name
     decides: `space` pins the fixed space sky, anything
     else (and the map-less fallback home) follows the
     clock - the system local time, which is the family
     timezone the design's world time means. */
  if(v->map && v->map->sky == WORLDMAPSKY_SPACE)
  {
    DAYLIGHT_SPACE(&v->daylight);
  }
  else
  {
    DAYLIGHT_NOW(&v->daylight);
  }

  /* The shadow pass runs before the frame's own drawing:
     it renders into its framebuffer, not the screen. */
  if(v->map)
  {
    APP_RENDERSHADOWS(v);
  }
  else
  {
    v->shadowactive = FALSE;
  }

  /* Step 7a: when the post chain stands, the 3D scene
     renders into its scene target and APP_POSTCOMPOSITE
     puts it on the screen through bloom and the ACES
     curve; the name labels and the HUD further down
     stay outside the chain, crisp and unbloomed.
     Without a target the scene draws direct to the
     window, exactly as step 6 did (and there the
     window's MSAA is what smooths it). */
  BOOL post = v->gfxpostready;
  if(post)
  {
    BeginTextureMode(v->gfxscene.target);
  }
  ClearBackground((Color){(unsigned char)v->daylight.skyr, (unsigned char)v->daylight.skyg,
                          (unsigned char)v->daylight.skyb, 255});
  BeginMode3D(camera);

  APP_DRAWSKY(v, camera);

  /* The lit shader's frame uniforms and the shadow map's
     texture unit, set once for everything lit this
     frame: the ground model and the map's blocks. */
  if(v->map && v->gfxready)
  {
    float time = (float)GetTime();
    APP_COLLECTLIGHTS(v);
    APP_SETFRAMEUNIFORMS(v, &v->gfxlit, time);
    APP_SETFRAMEUNIFORMS(v, &v->gfxwater, time);
    if(v->gfxshadowready)
    {
      rlActiveTextureSlot(APP_SHADOWSLOT);
      rlEnableTexture(v->gfxshadowdepth);
    }
  }

  /* While a map is loaded the built-in ground drops
     5 cm: a map's own ground ends at y=0 (the New York
     ground box, the family home's floor slab), and two
     opaque surfaces at exactly one height fight for
     the depth buffer - the floor flickers while you
     walk (z-fighting, step 5.4). At -0.05 the map's
     ground wins cleanly, and a map with no full ground
     of its own (the family home, whose garden has no
     ground block) keeps this plane as its lawn, 5 cm
     lower and visually unchanged. With no map loaded
     the built-in home keeps plane and grid at y=0,
     exactly as before.
     Step 6: in a map world the plane is the lit ground
     model now, so the sun lights it, the blocks' shadows
     fall on it and the lamps pool on it at night; the
     grid lines stay plain lines over it. */
  if(v->map)
  {
    if(v->gfxready && v->gfxgroundready)
    {
      float emissive = 0.0f;
      float specular[2] = {0.05f, 8.0f};
      float usenormal = 0.0f;
      float useemissivemap = 0.0f;
      if(v->gfxlit.emissive >= 0)
      {
        SetShaderValue(v->gfxlit.shader, v->gfxlit.emissive, &emissive, SHADER_UNIFORM_FLOAT);
      }
      if(v->gfxlit.useemissivemap >= 0)
      {
        SetShaderValue(v->gfxlit.shader, v->gfxlit.useemissivemap, &useemissivemap, SHADER_UNIFORM_FLOAT);
      }
      if(v->gfxlit.specular >= 0)
      {
        SetShaderValue(v->gfxlit.shader, v->gfxlit.specular, specular, SHADER_UNIFORM_VEC2);
      }
      if(v->gfxlit.usenormal >= 0)
      {
        SetShaderValue(v->gfxlit.shader, v->gfxlit.usenormal, &usenormal, SHADER_UNIFORM_FLOAT);
      }
      v->gfxgroundmodel.materials[0].maps[MATERIAL_MAP_DIFFUSE].color = (Color){110, 170, 90, 255};
      for(int j = 0; j < v->gfxgroundmodel.meshCount; j++)
      {
        DrawMesh(v->gfxgroundmodel.meshes[j],
                 v->gfxgroundmodel.materials[v->gfxgroundmodel.meshMaterial[j]],
                 MatrixTranslate(0.0f, -0.05f, 0.0f));
      }
    }
    else
    {
      DrawPlane((Vector3){0.0f, -0.05f, 0.0f}, (Vector2){80.0f, 80.0f}, (Color){110, 170, 90, 255});
    }
    APP_DRAWGRIDAT(-0.05f);
  }
  else
  {
    DrawPlane((Vector3){0.0f, 0.0f, 0.0f}, (Vector2){80.0f, 80.0f}, (Color){110, 170, 90, 255});
    DrawGrid(80, 1.0f);
  }
  if(v->map)
  {
    APP_DRAWMAP(v);
  }
  else
  {
    APP_DRAWHOME();
  }
  if(v->gfxshadowready)
  {
    rlActiveTextureSlot(0);
  }

  for(int i = 0; i < APP_MAXPEERS; i++)
  {
    APPPEER *peer = &v->peers[i];
    if(!peer->used || peer->participant == v->participant)
    {
      continue;
    }
    Color color = GRAY;
    if(strcmp(peer->type, "clone") == 0)
    {
      color = GOLD;
    }
    else if(strcmp(peer->type, "user") == 0)
    {
      color = SKYBLUE;
    }
    DrawCapsule((Vector3){peer->px, peer->py + 0.25f, peer->pz},
                (Vector3){peer->px, peer->py + 1.45f, peer->pz},
                0.35f, 8, 4, color);
  }

  EndMode3D();

  if(post)
  {
    EndTextureMode();
    APP_POSTCOMPOSITE(v);
  }

  /* name labels over the capsules - skipped while the
     peer is behind the camera, where the projection
     would fold the label back onto the screen (5.2) */
  for(int i = 0; i < APP_MAXPEERS; i++)
  {
    APPPEER *peer = &v->peers[i];
    char fallback[64];
    if(!peer->used || peer->participant == v->participant)
    {
      continue;
    }
    Vector3 anchor = {peer->px, peer->py + 2.05f, peer->pz};
    if(!COMMONS_POINTINFRONT(camera.position.x, camera.position.y, camera.position.z,
                             camera.target.x, camera.target.y, camera.target.z,
                             anchor.x, anchor.y, anchor.z))
    {
      continue;
    }
    const char *name = APP_PEERNAME(v, peer->participant, fallback, (int)sizeof(fallback));
    Vector2 pos = GetWorldToScreen(anchor, camera);
    DrawText(name, (int)pos.x - MeasureText(name, 18) / 2, (int)pos.y, 18,
             peer->speaking ? GOLD : RAYWHITE);
  }

  /* block labels (step 3/4): a clock's ticking time, a
     door's name - whatever the map or the block's script
     last set, floating over the block. A block behind
     the camera gets no label: GetWorldToScreen folds
     its position back onto the screen, so its label
     used to show up mirrored in front (step 5.2, found
     live by Dirk) */
  if(v->map)
  {
    for(int i = 0; i < v->map->count; i++)
    {
      WORLDMAPBLOCK *block = &v->map->blocks[i];
      if(!block->used || !block->haslabel || !block->label[0])
      {
        continue;
      }
      Vector3 top = (Vector3){block->px + block->offx,
                              block->py + block->offy + block->sy / 2.0f + 0.35f,
                              block->pz + block->offz};
      if(!COMMONS_POINTINFRONT(camera.position.x, camera.position.y, camera.position.z,
                               camera.target.x, camera.target.y, camera.target.z,
                               top.x, top.y, top.z))
      {
        continue;
      }
      Vector2 pos = GetWorldToScreen(top, camera);
      DrawText(block->label, (int)pos.x - MeasureText(block->label, 18) / 2, (int)pos.y, 18, RAYWHITE);
    }
  }

  /* status line, top-left */
  if(!v->welcomed)
  {
    DrawText(v->status, 16, 14, 20, MAROON);
  }
  else
  {
    char line[320];
    snprintf(line, sizeof(line), "World %lld - %s (participant %u)%s%s",
             v->worldid, v->name, v->participant,
             v->canspeak ? "" : " - you may not speak here",
             v->canmove ? "" : " - you may not move here");
    DrawText(line, 16, 14, 20, DARKGRAY);
  }

  /* step 1.1 debug line: frame rate, what the network
     service cost this frame and at its worst, what Axon
     sent in the last full second, and how often the
     connection has dropped since entering. Step 3 adds
     where the map came from; step 4 adds a paused script
     and its reason, when one tripped its budget. */
  {
    char debug[1152];
    char paused[300] = "";
    if(v->scripts && v->scripts->pausedcount > 0)
    {
      snprintf(paused, sizeof(paused), " - script paused: %.240s", v->scripts->lasterror);
    }
    /* step 6: which sky is overhead, and at daynight the
       clock the sun is following */
    char skytxt[48] = "";
    if(v->map && v->map->sky == WORLDMAPSKY_SPACE)
    {
      snprintf(skytxt, sizeof(skytxt), " - sky: space");
    }
    else
    {
      time_t now = time(NULL);
      struct tm local;
      localtime_r(&now, &local);
      snprintf(skytxt, sizeof(skytxt), " - sky: day/night %02d:%02d", local.tm_hour, local.tm_min);
    }
    /* step 7a: whether the post chain is finishing the
       frame, and on which target - absent when the
       world draws direct */
    char posttxt[24] = "";
    if(v->gfxpostready)
    {
      snprintf(posttxt, sizeof(posttxt), " - post: %s", v->gfxscenehdr ? "hdr" : "8-bit");
    }
    snprintf(debug, sizeof(debug),
             "FPS %d - service %.1f ms (max %.1f ms) - packages/s: control %d, movement %d, chat %d, pcm %d, other %d - connection dropped: %dx - %.200s%s%s%s",
             GetFPS(), v->servicelastms, v->servicemaxms,
             v->showncontrol, v->shownmovement, v->shownchat, v->shownpcm, v->shownother,
             v->disconnects, v->mapstatus, paused, skytxt, posttxt);
    DrawText(debug, 16, 42, 16, DARKGRAY);
    if(v->client && !WEBSOCKETCLIENT_ISCONNECTED(v->client))
    {
      DrawText("Connection to Axon lost.", 16, 66, 18, MAROON);
    }
  }

  /* chat lines, bottom-left, newest at the bottom */
  int basey = GetScreenHeight() - 120;
  DrawRectangle(8, basey - 8, 620, v->chatlinecount * 22 + 16, Fade(BLACK, 0.45f));
  for(int i = 0; i < v->chatlinecount; i++)
  {
    DrawText(v->chatlines[i], 16, basey + i * 22, 18, RAYWHITE);
  }

  if(v->talking)
  {
    DrawRectangle(GetScreenWidth() - 316, GetScreenHeight() - 68, 300, 30, Fade(MAROON, 0.75f));
    DrawText("YOU ARE SPEAKING - V held", GetScreenWidth() - 300, GetScreenHeight() - 62, 18, RAYWHITE);
  }
  else if(v->welcomed && !v->audiostarted)
  {
    DrawText("No audio device found - talking is not possible, chatting is.",
             GetScreenWidth() - 560, GetScreenHeight() - 62, 16, MAROON);
  }

  if(v->chatopen)
  {
    char line[300];
    snprintf(line, sizeof(line), "> %s_", v->chatinput);
    DrawText(line, 16, GetScreenHeight() - 34, 20, GOLD);
  }
  else
  {
    DrawText("WASD move - mouse look - Shift run - V talk (hold) - E use - T chat - Esc back",
             16, GetScreenHeight() - 30, 16, DARKGRAY);
  }
}

void APP_RUN(APP *v)
{
  /* Step 7a: MSAA 4x on the window, asked for before
     the window exists (the flag is a hint - a machine
     that cannot give it simply runs without, no log
     line of ours can see the difference). It smooths
     everything drawn straight to the window: the login
     and Upworld scenes, and the world itself whenever
     the post chain could not stand and the world draws
     direct. The post chain's scene pass renders into
     its own target, where rlgl offers no multisample
     render target in either raylib line this client
     builds against (5.5 and master alike) - there the
     ACES composite is the finish, and the day a raylib
     grows one, the scene target is where it lands. */
  SetConfigFlags(FLAG_MSAA_4X_HINT);
  InitWindow(1280, 720, "Yvonta Subworlds");
  SetExitKey(0);
  SetTargetFPS(60);

  while(!v->quit && !WindowShouldClose())
  {
    float dt = GetFrameTime();
    if(dt > 0.1f)
    {
      dt = 0.1f;
    }

    if(v->scene == APP_SCENEWORLD && v->client)
    {
      /* Step 1.1 diagnostics: time the service call, watch
         for connection drops, and roll the per-second
         package counts, so the debug line in the world
         scene measures the network path instead of the
         player having to describe a stutter. */
      double servicestart = GetTime();
      /* Timeout -1, not 0: with 0 a single lws_service call
         blocked for many seconds at a time on Dirk's system
         (max 24,985 ms measured in step 1.1, window hung);
         -1 lets the event loop use its own next-event
         timeout and returns promptly. Found and proven live
         by Dirk on 2026-12-24. */
      WEBSOCKETCLIENT_SERVICE(v->client, -1);
      v->servicelastms = (GetTime() - servicestart) * 1000.0;
      if(v->servicelastms > v->servicemaxms)
      {
        v->servicemaxms = v->servicelastms;
      }
      if(v->servicelastms > 250.0)
      {
        /* Step 1.2: a single service call once blocked the
           frame loop for ~25 seconds at ~2 packages/s with
           no disconnect, so the total alone names nothing.
           When a call crosses 250 ms, log where its time
           went - the client's own callback counters since
           the previous take: our receive dispatch, our send
           path, or neither (libwebsockets waiting itself). */
        WEBSOCKETCLIENTSTATS stats;
        WEBSOCKETCLIENT_TAKESTATS(v->client, &stats);
        E("slow service: %.1f ms - receive %d calls, %lld bytes, %.1f ms - send %d calls, %.1f ms - connection %d opened, %d closed, %d errors",
          v->servicelastms,
          stats.receivecalls, stats.receivebytes, stats.receivems,
          stats.writablecalls, stats.writablems,
          stats.established, stats.closed, stats.connerrors);
      }

      BOOL connected = WEBSOCKETCLIENT_ISCONNECTED(v->client) ? TRUE : FALSE;
      if(v->wasconnected && !connected)
      {
        v->disconnects++;
      }
      v->wasconnected = connected;

      v->countwindow += dt;
      if(v->countwindow >= 1.0)
      {
        v->showncontrol = v->countcontrol;
        v->shownmovement = v->countmovement;
        v->shownchat = v->countchat;
        v->shownpcm = v->countpcm;
        v->shownother = v->countother;
        v->countcontrol = 0;
        v->countmovement = 0;
        v->countchat = 0;
        v->countpcm = 0;
        v->countother = 0;
        v->countwindow = 0;
      }
    }

    /* The landed world's map, when the prefetch guessed
       wrong: WELCOME only set the flag (inside the receive
       callback, where a blocking HTTP call does not
       belong); the refetch itself runs here, once, outside
       WEBSOCKETCLIENT_SERVICE and before anything draws. */
    if(v->scene == APP_SCENEWORLD && v->maprefetchpending)
    {
      v->maprefetchpending = FALSE;
      if(v->worldid > 0 && v->worldid != v->mapworldid)
      {
        E("map: the map was fetched for world %lld, but Axon put you in world %lld - fetching the map again for world %lld",
          v->mapworldid, v->worldid, v->worldid);
        APP_FETCHMAP(v, v->worldid);
      }
    }

    /* Step 4: the world's scripts tick with the world -
       the clock keeps its time and the door its slide even
       while the chat is open, so this sits outside the
       input/chat split below. */
    if(v->scene == APP_SCENEWORLD && v->scripts)
    {
      SMARTSCRIPTS_TICK(v->scripts, dt, v->px, v->py, v->pz);
    }

    if(v->scene == APP_SCENELOGIN)
    {
      APP_UPDATELOGIN(v);
    }
    else if(v->scene == APP_SCENEUPWORLD)
    {
      APP_UPDATEUPWORLD(v, dt);
    }
    else
    {
      if(v->chatopen)
      {
        APP_UPDATEWORLDCHAT(v);
        /* step 8: typing is no reason to hover - gravity
           keeps its grip while the chat is open, with no
           wish and no jump. */
        if(v->welcomed)
        {
          APP_APPLYPHYSICS(v, 0.0f, 0.0f, FALSE, dt);
        }
      }
      else
      {
        APP_UPDATEWORLDINPUT(v, dt);
        if(IsKeyPressed(KEY_T))
        {
          APP_STOPTALK(v, TRUE);
          v->chatopen = TRUE;
        }
        else if(IsKeyPressed(KEY_ESCAPE))
        {
          APP_LEAVEWORLD(v);
        }
      }
    }

    BeginDrawing();
    if(v->scene == APP_SCENELOGIN)
    {
      APP_DRAWLOGIN(v);
    }
    else if(v->scene == APP_SCENEUPWORLD)
    {
      APP_DRAWUPWORLD(v);
    }
    else
    {
      APP_DRAWWORLD(v);
    }
    EndDrawing();

    /* The login call blocks on the API's answer, so it
       runs here - after the "Logging in..." frame is on
       screen - instead of inside the update. */
    if(v->scene == APP_SCENELOGIN && v->loginpending)
    {
      v->loginpending = FALSE;
      APP_PERFORMLOGIN(v);
    }

    /* The door choice's worldset call blocks the same
       way, so it runs here too - after the Upworld
       frame is on screen - instead of inside the
       update. On success it steps through the door
       (APP_ENTERWORLD); on a refusal it only changes
       the status line and the player stays here. */
    if(v->scene == APP_SCENEUPWORLD && v->choosepending)
    {
      v->choosepending = FALSE;
      APP_CHOOSEWORLD(v);
    }
  }

  /* Step 5's GL state goes down while the context is
     still alive; APP_DESTROY's calls are only a backstop. */
  APP_FREEMODELS(v);
  APP_GFXFREE(v);

  CloseWindow();
}
