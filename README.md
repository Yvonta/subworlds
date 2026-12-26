# Yvonta Subworlds — client, steps 1–4

Dirk's own 3D world client in C, decided 2026-12-23 in the
Subworlds design round: Subworlds gets its own project (Aura
stays the talk-to-clones app; EgoLink is Marlon's route).
Nothing here is pushed anywhere; this tree + zip is the
delivery, like the API, Axon and Brains before it.

## What step 1 is

A raylib window with two scenes:

- **The Upworld** — the local 3D menu from the design round.
  Not an Axon world: no network, no other participants. Your
  own capsule, a lit doorway labelled `Familiehuis - wereld
  <worldid>` (the `worldid` config key), quiet far-off spheres,
  and one line of text saying what this place is. **Enter**
  walks in, **Esc** closes.
- **The world scene** — on Enter the client connects to Axon
  (`axonurl`), sends the hello with the config's
  `apikey`/`userid` pair (the same hello Brains sends), and
  on WELCOME stores your participant id, spawn and rights.
  You stand in a simple family home: a ground plane and a
  hardcoded outline of wall boxes with a door gap and a roof
  slab. Other participants appear as capsules with name
  labels (gold for clones, blue for users), fed by PRESENCE
  and the nearby movement updates. **WASD + mouse** move and
  look, sent to Axon as movement intent on its tick (10 Hz);
  **Shift** runs. **T** opens chat: type, Enter sends a CHAT
  package, incoming lines appear bottom-left with the
  speaker's name. **Esc** sends BYE, disconnects and returns
  to the Upworld.

## Stap 1.1/1.2 diagnose — receive hardening, a debug line, a slow-service log

Dirk's first live run (2026-12-24): the Upworld is smooth,
but walking in the world stutters and freezes, with move
rights confirmed in the WELCOME. Own movement is local
prediction, so the stall sits in the world scene's network
path. Step 1.1 hardens the one known defect in that path
and adds measurement, so the next live run names the cause
instead of anyone guessing:

- **The receive path is a stream buffer now**
  (`src/streambuffer.c/.h`). Step 1 demanded that one
  libwebsockets callback carry exactly one 4112-byte
  package and closed the connection when the chunking
  differed - a chunking fact, not a protocol error. The
  buffer now appends whatever arrives and dispatches every
  complete, validated package in it, in wire order: split
  packages and several packages glued into one callback
  both come out whole, and a frame that fails validation
  is dropped one byte at a time until the header magic
  lines up again. Chunk shapes never close the connection
  any more. The protocol's `rx_buffer_size` is now
  `sizeof(BUSPACKAGE)`, so libwebsockets can deliver a
  whole package per callback where possible.
- **A debug line under the status line** in the world
  scene: `FPS`, the milliseconds the network service call
  took this frame and at its worst since entering
  (`service … ms (max … ms)`), the packages received in
  the last full second by group (`pakketten/s: controle,
  beweging, chat, pcm, overig`), and how often the
  connection has dropped since entering (`verbinding
  verbroken: Nx`). PCM is counted even though step 1
  otherwise ignores it.

**What to report back from the next live run:** walk
around for a minute and read the debug line while it
stutters. If `max` service time spikes into the tens of
milliseconds, the service call itself stalls. If the
freezes coincide with the **pcm** count rising - a clone
speaking floods the client with voice packages it must
chew through - the receive volume is the problem. If
`verbinding verbroken` climbs, the connection is dropping
and the freeze is the reconnect gap. And if all three stay
calm while the picture still hitches, the stall is not in
the network path at all, and the next look goes to the
rendering and the machine.

### Step 1.2 — inside the service call

The 1.1 run answered its own question, and the answer was
stranger than any of the guesses: the debug line froze at
`service max 24985.5 ms` with ~2 packages/s and **no**
disconnect - one single `WEBSOCKETCLIENT_SERVICE` call
blocked the frame loop for about 25 seconds, and then
everything continued. The total alone cannot say where
inside libwebsockets that time went, so step 1.2 measures
the inside (diagnostics only, no behaviour change):

- **The client times its own callback work** with a
  monotonic clock and counts the connection lifecycle.
  Accumulated per window and read by the app: receive
  invocations, bytes and milliseconds (the time around the
  streambuffer append + dispatch, which includes the app's
  own package handling), writable invocations and
  milliseconds (ring read + `lws_write`), and the counts
  of established / closed / connection-error events.
- **Lifecycle lines in the terminal log**, timestamped
  like everything else there: `Verbinden met host:port`
  when the connection is set up (host and port only, never
  the credentials), `Verbinding tot stand gekomen` when it
  is established, `Verbinding gesloten` when it closes,
  and the connection error with libwebsockets' reason
  string when there is one.
- **A `trage service:` log line** whenever one service
  call takes longer than 250 ms: the duration, then the
  counters accumulated since the previous such line -
  `ontvangst N oproepen, B bytes, X ms - verzenden N
  oproepen, Y ms - verbinding N geopend, N gesloten, N
  fouten`.

**How to read the `trage service:` line:** if the receive
milliseconds are close to the call's total, the time is
ours - the stream dispatch and the app's handling of what
arrived. If the writable milliseconds are close to the
total, it is the send path. If both are near zero while
the call took seconds, neither of our paths ran:
libwebsockets itself was waiting (socket, connect or
handshake territory), and the lifecycle lines around the
freeze in the terminal show what the connection was doing
at that moment.

**What to copy back from the next live run:** when it
freezes, copy the terminal lines from just before the
freeze through the `trage service:` line that follows it -
the timestamps show the gap, and the line itself says
where the time went.

### Stap 1.3 — the freeze is fixed

Dirk found and proved the cause live on 2026-12-24: the
service timeout itself. `APP_RUN` called
`WEBSOCKETCLIENT_SERVICE(v->client, 0)`, and with timeout
0 a single `lws_service` call on his libwebsockets build
could block inside the call for many seconds at a time —
24,985 ms at the worst, per the step 1.1 measurement —
while almost no traffic flowed. Passing **-1** instead,
so the event loop uses its own next-event timeout, makes
the call return promptly and walking is smooth. The fix
is that one argument in `src/app.c`; the diagnostics from
1.1 and 1.2 (debug line, service timing, `trage service:`
log) stay in, as they are what found this.

## Stap 2 — voice and login (Dirk named 1 + 5, 2026-12-24)

Step 2 adds the two things that turn the walking client
into a visiting client: you can **talk**, and you **log
in** instead of carrying a ready-made userid in the
config.

### Voice (PCM)

- **Audio library:** miniaudio, vendored as the single
  header `third_party/miniaudio/miniaudio.h` (David Reid;
  public domain / MIT-0 — the licence statements are at
  the end of that file), with `src/miniaudioimpl.c` as the
  one implementation unit and `src/audio.c/.h` as this
  project's own wrapper. One duplex device (default
  microphone + default output) at Axon's one format:
  **16000 Hz, mono, int16**.
- **Talking is push-to-talk: hold `V`.** While held, the
  capture ring is drained in **320-sample (20 ms)
  packages** — inside Axon's 20–40 ms norm. The package
  shape is exactly what Axon's human path expects
  (`src/buspackage.c` `BUSPACKAGE_BUILDPCM`, Axon
  `APP_PCMFROMHUMAN`): raw s16le samples, payload length =
  samples × 2, **no speaker header** — client→server PCM
  never carries one. On release, the remaining tail goes
  out and then **one ENDSTREAM with an empty payload**,
  which is what makes Axon finalise the utterance for its
  STT (`APP_ENDSTREAM` → `SPEECH_ENDUTTERANCE`). While
  you talk, a red **JE SPREEKT** indicator shows in the
  world scene. Nothing is captured before the press: the
  capture gate only opens while `V` is down.
- **Listening:** Axon sends each speaker's PCM with the
  8-byte speaker header (participant + per-speaker
  sequence). Each speaker gets his own **jitter buffer**
  (playback starts after 60 ms has buffered; an underrun
  goes back to buffering instead of stuttering; late or
  duplicate sequences are dropped; a speaker's ENDSTREAM
  drops his tail). Speakers sounding at the same moment
  are mixed and clamped.
- **Who applies spatial volume: Axon, not the client.**
  Axon's `APP_SENDPCM` multiplies every sample by the
  listener's own gain before queueing the package —
  `REALITY_CANHEAR`'s `1/(1+distance)`, halved once more
  across a soft room boundary, and nothing at all beyond
  the hearing radius or across a hard room boundary. The
  client therefore plays PCM **exactly as delivered**:
  no second gain and no panning on this side, or distance
  would be applied twice.
- The `T` text chat is unchanged and works next to voice.
  `SPEAKING` packages still colour the name labels, as in
  step 1. A machine without a usable audio device still
  enters the world; the world scene then says talking is
  not possible and chat remains.

### Login instead of config credentials

- Without a full config pair, the client now opens on a
  **login scene**: email + password (masked), Tab or click
  to switch field, Enter or the button to submit. The
  password is wiped from memory after every attempt,
  success or failure; it is never written anywhere and
  never logged.
- The flow is the one EgoLink proved against this API
  (`src/apiclient.c/.h`): POST JSON-RPC to
  `<apibaseurl>/appapi/v2` (`apibaseurl` config key,
  default `http://127.0.0.1:17901`), **`Api-Token` header
  on every call** — the API refuses even `login` without
  one, which is why the application token stays in the
  config; it is the app's token, not a personal login.
  `login` (params `email`, `password`) answers
  `result.data` with `userid` (the numeric account id),
  `email`, `sessionid`, `role`, `name`. The sessionid is
  then sent as a **cookie next to the Api-Token header**
  on `useridissue` with `targetid` = that account id, and
  its `result.data.userid` is the participant login token
  the Axon hello uses, together with the same Api-Token.
  Sessionid and issued userid live in memory only.
- **The 1403 case is said plainly in the scene:** a
  maintainer account cannot receive a userid (the API
  only issues them for user and clone rows), so the login
  scene tells you to log in with your normal user
  account. Other failures show the API's code and
  message (a wrong password is translated to Dutch).
- **One API truth worth knowing:** `useridissue`
  *replaces* the userid token of that account row. After
  a login, a userid you had saved earlier for the **same**
  account no longer works; the client uses the freshly
  issued one for as long as it runs.
- **Fallback kept:** if `subworlds.conf` still carries
  both `apikey` and `userid`, the login scene is skipped
  and the pair is used exactly as in step 1 — Dirk's
  current setup keeps working untouched.

### Live test for step 2 (Dirk's machine)

1. Start the local stack: API (17901), Axon (17903),
   Cortex, and Stefan's Brains, with Stefan in world 2 and
   your own user account in world 2 as well.
2. In `subworlds.conf`: `apikey` filled (the app token),
   `userid` **empty**, `apibaseurl=http://127.0.0.1:17901`,
   `axonurl` as you run it. Build and start the client.
3. Log in with your **normal user account** (not the
   maintainer account — that one stops at the 1403 text).
   You land in the Upworld; press Enter for the world.
4. Walk up to Stefan, **hold `V` and talk**, watch the
   JE SPREEKT indicator, release `V`. Stefan should hear
   the transcription and answer **in voice**; his name
   label colours while he speaks, and the debug line's
   `pcm` counter climbs while his answer plays.
5. Also check the old path still works: press `T`, type a
   line, Enter — Stefan answers typed chat as before.

### Stap 2.1 — sentence bursts no longer lose their start

Dirk, live on step 2: "hij slikt soms audio in, alsof de
audio sneller wil dan kan" — a clone's answer sometimes
lost pieces. The cause was on both sides of the wire:
Axon synthesises clone speech **per sentence** and sends
a finished sentence's PCM to listeners in one burst,
while the client's per-speaker playback ring held only
two seconds and dropped its oldest samples when full —
so any sentence longer than ~2 s lost its beginning.
The ring is now **12 seconds per speaker**
(`AUDIO_PLAYBACKCAPACITY`), sized for sentence bursts;
drop-oldest remains only as an emergency valve. A later
alternative, deliberately not done here: pacing the TTS
delivery at realtime inside Axon would fix this for
every client at once, at the cost of changing the
server all clients share.

### Stap 2.2 — the playback buffer grows again

Dirk, after step 2.1: the 12 seconds "mag wel groter
nog". The ring is now **30 seconds per speaker** — a
clone can speak a very long sentence indeed before the
client would have to drop anything. Same mechanism,
same emergency valve, just more room.

## Stap 3 — the world as data (Dirk named 3 + 4, 2026-12-24)

Step 1's family house was hardcoded in the client
(`APP_DRAWHOME`). From this step the world is **data**:
on entering a world the client first asks the API for
that world's map and builds the scene from it. The
hardcoded house stays in the tree as the fallback.

### The API side: one new method, `mapget`

The API already stored world maps (`mapversions`: a
draft/published flow with geometry validation, built
for Axon's presence geometry) and Axon already read
them over REST — but no JSON-RPC method on `/appapi/v2`
could hand a map to a client. Step 3 adds exactly one,
in the API's own patterns:

```
mapget {worldid}            (optional: {version})
  -> data {worldid, version, geometryhash, map}
```

`map` is the world's **published** map document (or the
asked-for version), parsed back into a JSON object.
Access follows the map code's existing read rule: the
session's user with a role in the world, the Api-Token's
maintainer with a role, or anyone for a public world.
Codes: `1401` no/invalid Api-Token, `1001` no worldid,
`1403` no access to this world, `1404` the world has no
published map, `1500` the stored map is not valid JSON.
The method lives in the API tree (`src/map.c`,
`MAP_MAPGET`) and is covered live below.

### The map format

One JSON document per world version. The first half is
the presence/audio geometry Axon already reads —
`bounds`, `floors`, `rooms`, `walls`, `doors`, `spawns`
— unchanged. Step 3 adds one key, **`objects`**: the
scene itself, a list of blocks.

```json
{"id": "frontdoor", "type": "box",
 "position": [0, 1.1, -3.5], "size": [1.2, 2.2, 0.18],
 "colour": [146, 102, 64], "label": "deur",
 "fields": {"slidespeed": 2},
 "script": "function onApproach() { ... }"}
```

- `id` — the block's name in its world (unique per map).
- `type` — `"box"` or `"sphere"`.
- `position` — the block's centre, `[x, y, z]` in metres.
- `size` — a box's full extents `[w, h, d]`; a sphere's
  `[radius]`.
- `colour` — `[r, g, b]` or `[r, g, b, a]`, 0–255.
- `label` — optional text shown floating over the block.
- `fields` — optional free-form object with the block's
  own starting values (step 4's scripts read it).
- `script` — optional JavaScript (step 4).

The client's parser (`src/worldmap.c`) is forgiving per
block on purpose: an entry with an unknown type or a
missing required field is skipped and logged, never
fatal — one future block cannot take a world down. Only
a document that is not JSON at all fails as a whole.

### The client side

World entry now runs: keep the login scene's API client
alive → **`mapget` prefetch for the configured
`worldid`** → parse → build the scene from the blocks →
connect to Axon as before. The world you actually land
in is your API account's `worldid` (Axon's WELCOME says
so), and **the landed world decides the map**: when the
WELCOME names another world than the prefetch, the
client fetches that world's map instead (one blocking
call in the frame loop, never inside the receive
callback) and logs the correction. So config `worldid`
is only the prefetch guess and the Upworld doorway
label — seed the world your account lands in (Stefan:
2, Gandhi/Bram: 1), whatever the config says. The
ground plane stays the client's. The debug line says
where the map came from, and for which world:

- `kaart: API - 14 blokken (wereld 2, versie 1)` — data,
  for the world named.
- `kaart: ingebouwd (API gaf geen kaart voor wereld 2)`
  — fallback: step 1's built-in house, drawn exactly as
  before. Any failure lands here (no map published for
  that world, API unreachable, unparsable document); the
  world still opens.

Without a login (the config fallback with `apikey` +
`userid` filled), the fetch runs on the Api-Token alone,
which the API honours for the token maintainer's own
worlds. The Upworld doorway keeps naming the configured
`worldid`, as in step 1.

### The seed: the family home as data

`seed/familyhome-map.json` is the house of step 1
expressed in the format above — the same floor slab,
walls with the door gap, lintel, roof and two trees —
plus the two smart blocks of step 4 below, and the
matching Axon geometry (bounds, rooms, walls, doors,
spawns) around them, so one document serves both Axon
and the client. `seed/familyhome-map.sql` publishes it
as version 1 of a world. To load it on your machine:

```sh
# 1. open seed/familyhome-map.sql and set the two lines
#    at the top: @worldid (the world to give the map to)
#    and @createdby (your maintainer's users.id)
# 2. load it into the API's database:
mariadb yvontaapi < seed/familyhome-map.sql
```

The SQL stores the document in the API's own canonical
form (the same byte shape the API's publish flow writes),
so its `geometryhash` matches what the API computes —
the seed was verified here by publishing it through the
API's validator and reading it back with `mapget`. The
script is safe to re-run: it replaces version 1.

## Stap 4 (schijf 1) — smart blocks

A block with a `script` is a smart block (Afterlife
design §3A). This first slice is **client-side
presentation behaviour only**: the script gives its own
block a small life — a clock that ticks, a door that
opens — inside this client.

### The engine

**QuickJS** (the engine the design names: small,
embeddable, with memory and interrupt controls), vendored
under `third_party/quickjs/` the way raylib and miniaudio
are vendored — release 2024-01-13, MIT licence, see
`third_party/quickjs/LICENSE`. Every scripted block gets
**its own runtime and context** when the map loads, so a
script can only ever touch its own block. The contexts
start bare: no file, network or system functions exist
in them, and this module adds only the API below.

### The script API

Globals a script can call:

- `getColour()` → `[r, g, b]`; `setColour(r, g, b)`
- `getLabel()` → text; `setLabel(text)` — the floating
  label over the block
- `getPosition()` → `[x, y, z]`, the position in the map
- `getOffset()` → `[x, y, z]`; `setOffset(x, y, z)` — a
  visual offset from that position; this is how the door
  slides (the map position itself never moves)
- `now()` → the world clock: seconds since world entry
- `log(text)` → the client's log, prefixed with the id
- `fields` → the block's `fields` object from the map
  (or `{}` when the block has none)

Events a script may define; the host calls them:

- `onTick(dt)` — every frame, `dt` in seconds
- `onApproach()` — the player came within 2.5 m
  (horizontal); fires once until he leaves again
- `onLeave()` — the player left that range
- `onUse()` — the player pressed `E` while near

### The hard budget

The 2026-12-23 decision, in client form: every script
call runs under a **wall-clock budget of 100 ms**,
enforced by QuickJS's interrupt handler, plus a 16 MB
memory limit per runtime. A script that overruns —
`while (true) {}` is the textbook case — is interrupted,
**paused** (its block is never called again), and the
pause plus the reason land in the log and on the debug
line: `script gepauzeerd: blok runaway: ...`. A script
that throws, or does not parse at all, is paused the
same way. Nothing a script does can hang or crash the
client; the frame loop and the other blocks carry on.
(In the design the owner is also *notified*; in this
client slice the log + debug line are that notice —
server-side notification belongs with the later
server-side slice.)

### The two seed examples

- **`wallclock`** — a small dark block on the front wall
  whose label is the world time as `HH:MM:SS`, updated
  every tick from `now()`.
- **`frontdoor`** — the door as its own block filling
  the front wall's door gap: it slides open
  (`setOffset`) when the player approaches, closes when
  he leaves, and `E` toggles it while he stands there.
  Its slide speed is its `fields.slidespeed`.

Both scripts are in the seed map, and both are in the
test suite verbatim (see below).

### Deliberately later (not in this slice)

- **Server-side script execution** — scripts run in
  this client only; Axon and the API never execute them.
- **Smart objects as Axon participants** — the design's
  `object` participant type (an object that can speak
  and hear) is not built; blocks here have no voice.
- **In-world editing** of blocks and scripts — maps
  still change through the API's draft/publish flow.
- **Objects reshaping or reprogramming themselves** —
  a script here can only restyle its own block (colour,
  label, offset), never its shape or its own code.
- Scripts reacting to anyone but the local player, and
  state shared between blocks.

### Live test for steps 3 + 4 (Dirk's machine)

1. Start the local stack: API (17901), Axon (17903),
   Cortex, and the Brains of whoever lives in the world
   you will enter (Stefan in world 2, or Gandhi/Bram in
   world 1).
2. Load the seed map for that world: edit the two lines
   at the top of `seed/familyhome-map.sql` (`@worldid`,
   `@createdby`) and run
   `mariadb yvontaapi < seed/familyhome-map.sql`.
3. Build and start the client as usual; log in (or use
   the config fallback) and enter the world. The debug
   line should read `kaart: API - 14 blokken (wereld N,
   versie 1)` with N the world you landed in — and the
   house you see is the same house as step 1, but now it
   **arrived as data**. If the config's `worldid` names
   another world, that is fine now: the log shows
   `map: kaart was opgehaald voor wereld X, maar Axon
   zette je in wereld N - kaart opnieuw ophalen voor
   wereld N` and the landed world's map replaces the
   prefetched one.
4. Look at the small dark block on the front wall, right
   of the door: its label is the **world clock**,
   ticking `HH:MM:SS` up from when you entered.
5. Walk at the **front door**: it slides open as you
   approach and closes behind you. Stand in front of it
   and press `E` — it toggles.
6. Talk to the resident as in step 2 (hold `V`) — voice,
   chat and movement are untouched by the map work.
7. The budget test: in the map data, temporarily give
   any block a runaway script — e.g. set the tree ball's
   `script` to
   `function onTick(dt) { while (true) {} }`
   (edit the seed JSON, re-run the SQL) — then re-enter
   the world. The client must **not** hang: that block's
   script is paused, the debug line shows
   `script gepauzeerd: blok treeball1: ...`, the clock
   keeps ticking and the door still opens. Remove the
   script and re-run the SQL to restore the seed.

## Stap 5 — meshes, rotation, textures, materials (Dirk named it, 2026-12-25)

Step 4's blocks could only be boxes and balls in flat
colours. Dirk's next step, in his words: objects should
make other shapes with vertices and indices, normals and
uvs — and the other things as standard built-ins: shaders,
textures. (His New York map, built with Gemini the same
evening, is all boxes because the Flatiron had to be one;
this step is what that map was asking for.) One rule
carries the whole step: **the map names things, the client
owns what the names mean** — no image data and no shader
code ever arrives as map data.

### The mesh shape

A third `type`: `"mesh"`, the block's own geometry as raw
arrays in the map entry:

```json
{"id": "flatiron", "type": "mesh",
 "position": [0, 3, -14], "colour": [152, 134, 114],
 "vertices": [-2,-3,-1.5, ...], "indices": [0, 1, 2, ...],
 "normals": [...], "uvs": [...]}
```

- `vertices` — flat `[x, y, z]` triples, **relative to
  the block's position** (its centre). `indices` — flat
  triangle triples into the vertices. `normals` — one
  `[x, y, z]` per vertex, **optional**: absent, the
  parser computes flat normals from the indices.
  `uvs` — one `[u, v]` per vertex, optional: absent,
  zeros.
- `size` is **optional** for a mesh and unused for
  drawing; without it the parser fills it with the
  mesh's bounding box (which is also where the label
  floats).
- Hard validation in the parser (`src/worldmap.c`): at
  most **8192 vertices** and **24576 indices** per block,
  the index count a multiple of 3, every index naming an
  existing vertex, the array lengths in agreement, and
  every number finite. A mesh that breaks a rule is
  skipped per-entry with the usual log line — never a
  crash, never a half-loaded world. The vertex cap also
  keeps indices inside raylib's unsigned-short range.
- The client builds a raylib `Mesh` from the arrays once
  at map load (`UploadMesh` via `LoadModelFromMesh`),
  draws it per frame under the block's transform, and
  unloads it on world exit. The arrays are **copied**
  into the model: the map frees its own, the model frees
  its copies, neither frees the other's.

### Rotation

Every shape gains an optional `"rotation": [rx, ry, rz]`
in **degrees**, applied around the block's own centre.
All blocks now draw through a per-block raylib `Model`
(boxes and spheres included — `GenMeshCube` /
`GenMeshSphere` at build time) under one transform:
rotation first, then the position plus the script's
offset. Scripts gain the matching pair next to the
offset pair: `getRotation()` / `setRotation(rx, ry, rz)`,
starting from the map's rotation. Rotation is **visual
only** — Axon's geometry (rooms, walls, hearing) never
sees it, exactly as the offset never moved a block's map
position.

### Built-in textures, by name

An optional `"texture"` names one of a small built-in
set — **brick, wood, stone, asphalt, grass, glass,
metal** — that the client **generates procedurally** at
startup (256×256 deterministic patterns, the same on
every machine; no image files, no downloads). The name
resolves to the generated `Texture2D` on the block
model's diffuse map; the block's colour tints it. Boxes
and meshes draw with their UVs (raylib's cube/sphere
UVs; a mesh's own `uvs`). An unknown name falls back to
flat colour with one log line.

### Built-in materials, by name

An optional `"material"` names the shading: **matte**
(the default look of steps 1–4), **glass** (drawn at
about 0.35 alpha), **metal** and **emissive** and
**water** — the last three are small GLSL shaders
**compiled into the client** (`src/app.c`): metal is one
directional light with a diffuse term and a specular
highlight (the camera position is fed in per frame),
emissive is unlit and brighter than matte, water scrolls
and wobbles its UVs on a `time` uniform at about 0.8
alpha. No shader code ever comes from map data — a map
names a material and that is all. An unknown name falls
back to matte with one log line. Texture and material
combine freely; for glass and water the material sets
the alpha over the colour's.

### The converter: AI models in

AI 3D generators export Wavefront `.obj`; the map wants
the arrays above. `tools/obj2mesh.py` (Python, standard
library only) bridges them:

```sh
python3 tools/obj2mesh.py model.obj [--size METRES] [-o out.json]
```

It reads `v`/`vt`/`vn`/`f` (polygon faces fan-triangulated,
vertices deduplicated per position/normal/uv combination),
recentres on the bounding-box centre — a mesh block's
vertices are relative to its position — and with
`--size` scales uniformly so the largest dimension is
that many metres. Normals and uvs ride along when the
`.obj` carries them and are omitted when it does not
(the parser's defaults cover both). The output is one
map-object fragment; add `id`, `position` and `colour`
in the map. `tools/prism.obj` is the hand-written test
input — a triangular prism, the Flatiron shape — and its
converted fragment is in the test suite verbatim.

### The demo seed

`seed/newyork-mesh-demo.json` / `.sql` is a **separate
tiny demo world** (the family-home seed is untouched):
the converted prism as a brick-textured mesh that slowly
turns on its script, a water-material plane, a glass box
(glass texture + glass material) and an emissive sphere
that pulses. Its geometry half mirrors the New York
map's minimal shape — one open room, no walls, the spawn
trio — so it publishes the same way. Load it into its
**own** world, not over the family home:

```sh
# set @worldid / @createdby at the top of the .sql first
mariadb yvontaapi < seed/newyork-mesh-demo.sql
```

### Live test for step 5 (Dirk's machine)

1. Load the demo seed into a fresh world (above) and
   point the account you log in with at that world, the
   way Stefan's world 2 works.
2. Enter the world. Four objects: the **brick prism**
   stands turned 30° and slowly keeps turning (its
   script's `setRotation`), the **water plane** drifts
   and glints, the **glass box** is see-through, the
   **lamp sphere** glows and pulses.
3. What only your screen can judge: whether the brick
   wraps the prism the way the UVs say, whether metal's
   highlight moves as you walk (try a `material: "metal"`
   block of your own), and how two transparent blocks
   behind each other sort — the client does not sort
   transparent blocks against each other in this step.

### Stap 5.1 — the ImageDrawLineV fix (2026-12-25)

Dirk's first real build of step 5 stopped in
`APP_MAKETEXTURE`: the procedural textures drew their
lines with `ImageDrawLine(&image, (Vector2){...},
(Vector2){...}, color)` — but in the real raylib,
`ImageDrawLine` takes plain int coordinates; the
Vector2 form is a different function, `ImageDrawLineV`.
All five calls (wood, grass, two in glass, metal) now
call `ImageDrawLineV`, arguments unchanged. The bug
survived the headless checks because the stub header in
`tests/stubs/raylib.h` declared `ImageDrawLine` with
the Vector2 signature — the stub itself was wrong.
Two fixes against a repeat: the stub now declares both
forms with their real signatures (plus the real `bool`
returns of `WindowShouldClose`, `IsKeyDown`,
`IsKeyPressed` and `IsMouseButtonPressed`), so the old
call is now a compile error against the stub too; and
all fifteen client sources were type-checked against
the **real** `raylib.h`/`raymath.h` (raysan5 master,
and the 5.5 release — `ImageDrawLineV` has the same
signature in 5.0, 5.5 and master, so the fix is right
across versions): zero warnings, and no other
signature mismatch anywhere. Suite still 198/198,
plain and ASan/UBSan.

### Stap 5.2 — labels behind the camera (2026-12-25)

Dirk, live in the mesh-demo world: a block's label
showed in front of him, and the **same label again,
mirrored, for a block behind him**. The labels are 2D
overlay text drawn at `GetWorldToScreen(anchor,
camera)` — and for a point behind the camera that
projection folds back onto the screen at a mirrored
position instead of landing off-screen. Nothing
checked "in front" before projecting. All three label
paths had the flaw: the **block labels**, the
**participant name labels** over the capsules, and the
Upworld's **doorway label** (visible there once the
orbiting camera turns its back on the doorway). The
fix is a guard, not a new projection: a label is drawn
only when its anchor is in front of the camera —
`COMMONS_POINTINFRONT` in `commons.c` takes the
camera's position and target plus the anchor point
and returns TRUE only when the dot product of the
view direction with the camera-to-anchor vector is
positive, so a point exactly side-on is hidden too.
Position above the block, size and colour are
unchanged. The helper is pure, so the suite tests it
directly: ahead → visible, behind → hidden, side-on
→ hidden, plus a moved, pitched camera and a camera
with no view direction — ten new checks, suite now
**208/208**, plain and ASan/UBSan, and all fifteen
sources still compile warning-free against the stub
and the real raylib headers (master and 5.5). What
only Dirk's screen proves: turn your back on a
labelled block and the mirrored label is gone.

### Stap 5.3 — custom meshes rendered black (2026-12-25)

Dirk, live in his New York update: the **Flatiron
prism and the Bow Bridge — the two custom meshes —
stood pitch black** in the world, while every box and
sphere around them looked right. The cause is in
`APP_BUILDMODELS`: it copied a mesh block's vertices,
texcoords, normals and indices into the raylib `Mesh`
but never allocated `mesh.colors`. raylib's shaders
multiply texture × diffuse × **vertex colour**; with
no colour buffer the attribute reads black, so the
whole mesh renders black whatever its texture and
block colour say. Boxes and spheres were immune —
`GenMeshCube`/`GenMeshSphere` fill white vertex
colours themselves; a hand-built mesh has to do it by
hand. The fix: the mesh branch now also fills
`mesh.colors` — `vertexCount × 4` unsigned chars, all
255 (opaque white), through the new
`COMMONS_MESHCOLOURS` helper. White is the right fill:
the block's own colour already tints through the
material diffuse, so the vertex colour must not tint
a second time. Ownership matches the other arrays —
malloc'd here, handed to the model, freed by
`UnloadModel`; the no-memory path frees it with the
rest. It is the only hand-built `Mesh` in the tree
(the grep is one line long). The suite cannot link
`app.c` (it needs the window), so the regression pin
sits on the helper `APP_BUILDMODELS` calls: non-NULL,
the full `vertexcount × 4` bytes (touching them all
under ASan trips on a short allocation), every byte
255, and NULL for a non-positive count — five new
checks, suite now **213/213**, plain and ASan/UBSan,
and all fifteen sources still compile warning-free
against the stub and the real raylib headers (master
and 5.5). What only Dirk's screen proves: the
Flatiron and the bridge show their stone and wood
again instead of black.

### Stap 5.4 — the flickering floor (2026-12-25)

Dirk, live in New York: **the floor flickered while
walking, like two layers lying on each other** — his
own description, and exactly right. `APP_DRAWWORLD`
always drew the client's built-in ground (an 80×80
green plane plus `DrawGrid`) at y=0, and then the
map. A map's own ground ends at exactly y=0 — the
New York ground box (centre −0.05, height 0.1) and
the family home's floor slab alike — so over the
central 80×80 m two opaque surfaces lay at one
height and fought for the depth buffer: z-fighting.
The fix is in the client, not the maps: while a map
is loaded, the built-in plane drops to y=−0.05 and
the grid goes with it (hand-drawn by
`APP_DRAWGRIDAT`, because raylib's `DrawGrid` is
nailed to y=0; its declaration joined the stub
header, with `DrawLine3D`'s real signature). The
map's ground now wins cleanly everywhere. The
family-home map has no ground block of its own —
its garden is this plane — so it simply keeps the
plane as its lawn, 5 cm lower and visually
unchanged; the house's floor slab, whose top is
also y=0, stops fighting too. With no map loaded,
the built-in fallback home keeps plane and grid at
y=0, byte-for-byte the old code path, and the
Upworld scene (its own separate plane) is untouched.
The change lives in `app.c`, which the suite cannot
link (it needs the window), so nothing new is
unit-pinned; the suite stays **213/213**, plain and
ASan/UBSan, and all fifteen sources still compile
warning-free against the stub and the real raylib
headers (master and 5.5). What only Dirk's screen
proves: the New York floor lies still while he
walks.

## What this is not yet

No avatars or GLB, no world editing, one world choice
in the Upworld. Smart blocks are slice 1 (see stap 4
above for what is deliberately later), and step 5's
surfaces are the built-in set only — a map cannot bring
its own images or shaders. All of that is later steps,
in the order Dirk names them.

## Build and run (Dirk's machine)

Needs raylib the way Aura already builds it there, plus
libwebsockets, cJSON and libcurl (Axon/Brains already use
all three; miniaudio is vendored, see step 2 above).

```sh
cd subworlds
cmake -S . -B build -DSUBWORLDS_TESTS=ON
cmake --build build
./build/test_protocol        # protocol checks, no window
cp subworlds.conf.example subworlds.conf
chmod 600 subworlds.conf     # fill in apikey (app token);
                             # userid stays empty for login
./build/subworlds --config subworlds.conf
```

ASan variant, the way the sibling projects do it:
`-DSUBWORLDS_ASAN=ON` on the cmake line.

If linking complains about a static libcurl in /usr/local
("DSO missing from command line", e.g. `SSL_set_session`):
the build resolves libcurl through pkg-config, which adds
the static archive's own dependency list (OpenSSL and
friends) to the link line — or force the system shared
library instead with
`-DCURL_LIBRARY=/usr/lib/x86_64-linux-gnu/libcurl.so` on
the cmake line.

Config loading is the shared Yvonta way: built-in defaults →
`key=value` file via `--config` (fallback `SUBWORLDS_CONFIG`,
default `./subworlds.conf`) → `SUBWORLDS_` environment
override. Defaults: `axonurl=ws://127.0.0.1:17903` and
`apibaseurl=http://127.0.0.1:17901` (the local stack),
`worldid=1`, credentials empty. Without a full config pair
the client opens on the login scene; log in with **your own
user account** — a maintainer account stops at 1403 and a
clone's userid gets the hello refused (409), as the EgoLink
demo found.

## Layout

- `src/main.c` — entry point, `--config` resolution, logging.
- `src/app.c/.h` — the three scenes (login, Upworld, world),
  Axon receive dispatch, movement prediction, chat, voice.
- `src/config.c/.h` — the shared config mechanism.
- `src/apiclient.c/.h` — new in step 2: the API login flow
  (login → session cookie → useridissue) over libcurl,
  with the response parsing separated from the transport
  so the tests can pin it to the API's real shapes.
  Step 3 added `mapget` (with a 4 MB response ceiling of
  its own; the other methods keep the 64 KB one) and kept
  the client alive past the login scene, so world entry
  fetches the map on the login's session.
- `src/worldmap.c/.h` — new in step 3: the map document
  parser — the `objects` array into blocks (type,
  position, size, colour, label, fields, script), with
  per-block skip-on-error. Step 5 added the `mesh` type
  (vertices/indices/normals/uvs with caps and
  validation, flat normals computed when omitted),
  `rotation`, and the `texture`/`material` name fields.
- `src/smartscript.c/.h` — new in step 4: one QuickJS
  runtime per scripted block; the script API (colour,
  label, position, offset, `now()`, `log()`, `fields`),
  the events (tick/approach/leave/use), and the hard
  per-call budget that pauses an overrunning script.
  Step 5 added the rotation pair (`getRotation` /
  `setRotation`) beside the offset pair.
- `src/app.c` step 5 lives here too: the procedural
  texture generator, the three built-in material
  shaders as GLSL strings, and the per-block Model
  build/draw/free path (`APP_BUILDMODELS`,
  `APP_DRAWMAP`).
- `third_party/quickjs/` — the vendored QuickJS engine
  (2024-01-13, MIT — see its `LICENSE` there).
- `seed/familyhome-map.json` / `seed/familyhome-map.sql` —
  the family home as data (step 3): the map document and
  the SQL that publishes it as a world's version 1.
- `seed/newyork-mesh-demo.json` / `.sql` — step 5's demo
  world: the converted prism mesh with brick texture and
  a turning script, a water plane, a glass box, an
  emissive sphere. Its own world, not the family home.
- `tools/obj2mesh.py` — step 5's converter: Wavefront
  `.obj` (what AI 3D generators export) to a mesh map
  object, recentred and optionally scaled. Python
  standard library only. `tools/prism.obj` is its
  hand-written test input.
- `tools/fetch-quickjs.sh` — fetches the QuickJS sources
  into `third_party/quickjs` on a fresh clone (QuickJS is
  third-party, Bellard/MIT, so the repo fetches it instead
  of carrying it; the zip carries it vendored, where the
  script simply does nothing). Lands on the last commit
  that still has `libbf.c` (2024-02-14) — the same
  approach `maak-live-iso.sh` uses.
- `src/audio.c/.h` — new in step 2: the miniaudio wrapper —
  duplex device, push-to-talk capture ring, per-speaker
  jitter-buffered playback. The device-free core is what
  the tests drive.
- `src/miniaudioimpl.c` — the one miniaudio implementation
  unit; `third_party/miniaudio/miniaudio.h` is the vendored
  library itself.
- `src/buspackage.c/.h`, `src/websocketclient.c/.h` — copied
  from the Aura protocol step (`aura-protocol/src/`), which
  already speaks the built Axon's wire format; names kept.
  One change: the lws callback's unused `user` parameter is
  now explicitly voided, so the file compiles warning-free.
  Step 2 added the outbound PCM builder to buspackage and
  its sender to the websocketclient.
- `src/streambuffer.c/.h` — new in step 1.1: reassembles
  whole buspackages from the websocket byte stream (see the
  diagnose section above); the websocketclient's receive
  path runs through it.
- `src/packagering.c/.h` — copied from Axon (the
  websocketclient's send queue).
- `src/commons.c/.h`, `src/linkedlist.c/.h`, `src/log.c/.h` —
  copied from Brains, unchanged.
- `tests/test_protocol.c` — the protocol checks, copied with
  the helpers from the Aura protocol step.
- `tests/stubs/raylib.h` — a declarations-only stub used for
  headless compile checks where raylib is not installed.
  Never link against it. `tests/stubs/raymath.h` is its
  companion for the three matrix helpers step 5 uses.

Style follows Dirk's C conventions, as in the API, Axon and
Brains: `FILENAME_FUNCTIONNAME` capitals, one typedef struct
per file group named after the file, `#pragma once`, the
properties variable is `v`, opening brace on its own line,
lowercase config keys without underscores.

## Verified here (build VM, no raylib, no display)

- `tests/test_protocol.c`: **198/198 checks pass**, in a plain
  build and in an ASan/UBSan build — wire sizes (BUSPACKAGE
  4112, HELLO 256 with userid at offset 128, MOVEINPUT 16,
  MOVESTATE 32, speaker header 8), Axon-shaped
  welcome/error/presence/speaking/nearby/chat parses, the
  negative validation cases, and step 1.1's stream
  reassembly: a package split 4096 + 16, two packages
  coalesced in one chunk, and garbage + an invalid frame in
  front of a package fed one byte at a time (only the good
  package is dispatched, exactly once). Step 2 added: the
  outbound PCM builder (raw samples, no header, Axon's
  limits) and its round-trip behind a speaker header; the
  audio rings headlessly — capture gated by push-to-talk,
  the 60 ms jitter threshold, duplicate-sequence drop,
  two-speaker mixing with clamping, ENDSTREAM clearing;
  and the login parsers against the API source's exact
  shapes — login success, login 1401, useridissue success,
  useridissue 1403. Step 2.1 added the sentence-burst
  regression (a 3 s burst plays from its first sample).
  Steps 3+4 added: the map parser (a valid map with box,
  sphere and smart block; a map without objects; malformed
  JSON; an unknown block type skipped); the `mapget`
  answer parser (success with version, and the 1404
  shape); the **script budget** — a `while (true) {}`
  script is interrupted and paused while a well-behaved
  script in the same world keeps ticking, and the tick
  returns promptly; a throwing script and an unparsable
  script, paused the same way; and the two seed scripts
  **verbatim** — the clock's label follows the stub world
  clock as `HH:MM:SS`, the door slides open on approach,
  toggles on `E`, and closes on leave — plus the rest of
  the script API (position, colour round-trip, `now()`,
  `log()`).
- All fifteen client sources compile with
  `gcc -std=c11 -Wall -Wextra` against the stub raylib
  header (extended in step 5 with the model/mesh/material/
  texture/shader declarations, plus a stub raymath.h)
  and the real libwebsockets/cJSON headers: **zero
  warnings** (miniaudio's implementation unit included;
  the vendored QuickJS sources build with `-w`, as
  third-party code — and under ASan but not UBSan, whose
  nonnull-argument checks upstream QuickJS trips).
  Step 5.1 added the stronger check the stub cannot
  give: all fifteen sources also compile warning-free
  against the **real** `raylib.h`/`raymath.h` headers
  (raysan5 master and the 5.5 release) — that is the
  check that would have caught the `ImageDrawLine`
  signature bug before it reached Dirk's machine, and
  the stub's declarations were re-verified against the
  real header line by line at the same time.
- The CMake build itself was exercised here with a stub
  raylib config package (the VM has no raylib): configure
  plus the `test_protocol` target build and run, plain
  and `-DSUBWORLDS_ASAN=ON`. Step 5's suite was built and
  run with the direct gcc line (the same sources and
  flags the CMake test target uses), plain and
  ASan/UBSan: 198/198 both ways.
- The API side was verified live here too: the API's own
  suite still passes **18/18** with `mapget` built in,
  and a smoke run against the real API + a real database
  published the seed through the API's own validator and
  read it back: `mapget` returns the whole document
  (Axon geometry + 14 objects, both smart blocks intact),
  the token-only read works for the owner's token, and
  the error shapes are `1404` (no map), `1401` (no
  token), `1403` (a stranger's token), `1001` (no
  worldid). The real `mapget` answer was then fed through
  the client's own parser and script engine: 14 blocks,
  the clock labels `00:00:01` after one ticked second,
  and the door's offset reaches −1.15 on approach.
- Step 5 added to the suite: the mesh parser — a valid
  minimal mesh with normals/uvs carried through; a mesh
  without them (flat normals computed: the fixture
  triangle faces +z; uvs zero; the bounding box as size);
  four broken meshes skipped per-block with a plain box
  surviving beside them (index out of range, normals of
  the wrong length, an index count that is not a
  multiple of 3, a `1e999` vertex that parses to
  infinity); both caps refused (8193 vertices, 24579
  indices, generated into the fixture); rotation /
  texture / material parsing, with unknown names falling
  back (flat colour, matte) and the blocks kept; the
  converter's prism fragment **verbatim** (18 vertices,
  24 indices, bounding box 4×6×3, the hypotenuse normal
  carried through); and a scripted mesh block that
  ticks, approaches and uses while its script turns it
  with `setRotation` and reads the angle back with
  `getRotation`. The demo seed was also run through the
  real parser and engine here: 4 blocks, the prism's
  rotation at exactly 60° after two ticked seconds, the
  lamp mid-pulse, nothing paused. The converter itself
  was run on `tools/prism.obj` (18 vertices, 8 triangles
  out) and its `--size` path by hand.

## Only Dirk's machine can prove

- The real build against the real raylib, the window, and
  everything rendering: the Upworld scene, the home, the
  capsules and labels. **Rendering is not proven here** —
  there is no raylib and no display on the build VM.
- A live session against the local Axon: hello → WELCOME,
  movement of a second participant (a clone, e.g. Bram or
  Gandhi, or Marlon's client), and two-way chat.
- **Step 2's live parts** (see the live test above): the
  real microphone and output device through miniaudio,
  the login against the real API (including a real 1403
  from the maintainer account), holding `V` and talking
  to Stefan in world 2 and hearing his spoken answer, and
  typed chat still working beside it. The parsers, the
  PCM framing and the audio rings are proven headlessly
  here; the devices and the conversation are not.
- **Steps 3+4's live parts** (see the live test above):
  the seed loading into Dirk's real API database, the
  house arriving from data on his screen, the clock
  block's label rendering and ticking, the door sliding
  in the real window, and the runaway-script pause
  showing on the real debug line. The fetch, the parse,
  the scripts and the budget are proven here against the
  real API and the real client code; the rendering and
  the feel are his screen's to judge. Also open: whether
  step 2.2's 30-second playback ring ends the swallowed
  audio for good with Stefan's long sentences.
- **Step 5's rendering, whole and entire**: there is no
  raylib on this VM, so no mesh has been drawn here, no
  texture generated on a GPU, no shader compiled. The
  parser, the validation, the script side and the demo
  seed's behaviour are proven headlessly (above); whether
  the prism stands and turns, the brick wraps it as its
  UVs say, the metal highlight moves with the camera,
  the water glints and the glass is truly see-through —
  and how two transparent blocks sort against each
  other — is for the live test in the stap 5 section.

## Known limits (not defects)

- **Names of people already present.** Axon tells a joiner
  who arrives later, not who was already there (the
  presence-on-join gap, Dirk 2026-12-22: "leave it for now").
  A participant who was in the world before you shows as
  `deelnemer <id>` until he speaks or rejoins; his capsule
  and position are correct from the first movement update.
- **Own position is a prediction.** Axon owns the real
  position; the client integrates the same intent with
  Axon's own numbers (walk 1.6, run 4.5 m/s) so the camera
  moves without waiting for the server. Walls do not stop
  you yet — Axon with a loaded map corrects the server
  side; the client's own map (step 3) is for the scene
  and the smart blocks, not for collision.
- The `worldid` config key labels the Upworld doorway and
  names the map prefetch only. The world you land in is
  your API account's `worldid`, as with every Axon client,
  and the landed world's map is the one drawn (a mismatch
  refetches once, after the WELCOME).
- **Login is one blocking call.** Pressing Enter draws the
  "Inloggen..." frame first, then the window waits for the
  API's answer (15 s timeout worst case, a second or two
  locally). Simple and honest for a local stack; a network
  thread is a later step's luxury.
- **The map fetch is a blocking call too** (step 3): the
  same shape as login — entering a world waits for the
  `mapget` answer (or its timeout) before the Axon
  connection starts. Locally it is a second or less; a
  failed fetch never blocks the world itself, it just
  lands on the built-in house.
- **The login session is not logged out on exit.** The
  sessionid simply dies with the process memory, like
  EgoLink's client; the API session remains until it
  expires there.
