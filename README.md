# Yvonta Subworlds — client, steps 1–8

Dirk's own 3D world client in C, decided 2026-12-23 in the
Subworlds design round: Subworlds gets its own project (Aura
stays the talk-to-clones app; EgoLink is Marlon's route).
Nothing here is pushed anywhere; this tree + zip is the
delivery, like the API, Axon and Brains before it.

## What step 1 is

A raylib window with two scenes:

- **The Upworld** — the local 3D menu from the design round.
  Not an Axon world: no network, no other participants. Your
  own capsule, quiet far-off spheres, and **a door for every
  world you may enter**, each labelled with its world's
  name. After a login the doors are the worlds your account
  owns or belongs to (the API's `worldlist`); the configured
  `worldid`'s door starts selected, and your account's
  current world wears a gold sphere. Click a door to select
  it, click the selected door (or press **Enter**) to step
  through: the client first sets your account's world with
  the API's `worldset`, so you land in the chosen world for
  real — see the world-choice section below. Without a
  login (the config fallback) there is one door, for the
  configured world. **Esc** closes.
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

## Step 1.1/1.2 diagnostics — receive hardening, a debug line, a slow-service log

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
  the last full second by group (`packages/s: control,
  movement, chat, pcm, other`), and how often the
  connection has dropped since entering (`connection
  dropped: Nx`). PCM is counted even though step 1
  otherwise ignores it.

**What to report back from the next live run:** walk
around for a minute and read the debug line while it
stutters. If `max` service time spikes into the tens of
milliseconds, the service call itself stalls. If the
freezes coincide with the **pcm** count rising - a clone
speaking floods the client with voice packages it must
chew through - the receive volume is the problem. If
`connection dropped` climbs, the connection is dropping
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
  like everything else there: `Connecting to host:port`
  when the connection is set up (host and port only, never
  the credentials), `Connection established` when it
  is established, `Connection closed` when it closes,
  and the connection error with libwebsockets' reason
  string when there is one.
- **A `slow service:` log line** whenever one service
  call takes longer than 250 ms: the duration, then the
  counters accumulated since the previous such line -
  `receive N calls, B bytes, X ms - send N
  calls, Y ms - connection N opened, N closed, N
  errors`.

**How to read the `slow service:` line:** if the receive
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
freeze through the `slow service:` line that follows it -
the timestamps show the gap, and the line itself says
where the time went.

### Step 1.3 — the freeze is fixed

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
1.1 and 1.2 (debug line, service timing, `slow service:`
log) stay in, as they are what found this.

## Step 2 — voice and login (Dirk named 1 + 5, 2026-12-24)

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
  you talk, a red **YOU ARE SPEAKING** indicator shows in the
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
  message (a wrong password gets a plain English message).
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
   YOU ARE SPEAKING indicator, release `V`. Stefan should hear
   the transcription and answer **in voice**; his name
   label colours while he speaks, and the debug line's
   `pcm` counter climbs while his answer plays.
5. Also check the old path still works: press `T`, type a
   line, Enter — Stefan answers typed chat as before.

### Step 2.1 — sentence bursts no longer lose their start

Dirk, live on step 2: "it sometimes swallows audio, as if the
audio wants to go faster than it can" — a clone's answer sometimes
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

### Step 2.2 — the playback buffer grows again

Dirk, after step 2.1: the 12 seconds "could be bigger
still". The ring is now **30 seconds per speaker** — a
clone can speak a very long sentence indeed before the
client would have to drop anything. Same mechanism,
same emergency valve, just more room.

## Step 3 — the world as data (Dirk named 3 + 4, 2026-12-24)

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
 "colour": [146, 102, 64], "label": "door",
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
alive → (from a door choice) **`worldset` moves the
account's `worldid` to the chosen world** → **`mapget`
prefetch for the chosen world** (the Upworld choice,
preselected by the config `worldid`) → parse → build
the scene from the blocks → connect to Axon as before.
The world you land in is your API account's `worldid`
(Axon's WELCOME says so) — which the door choice just
set — and **the landed world decides the map**: when
the WELCOME names another world than the prefetch (an
account moved between the choice and the hello, say),
the client fetches that world's map instead (one
blocking call in the frame loop, never inside the
receive callback) and logs the correction.
The ground plane stays the client's. The debug line
says where the map came from, and for which world:

- `map: API - 14 blocks (world 2, version 1)` — data,
  for the world named.
- `map: built-in (the API gave no map for world 2)`
  — fallback: step 1's built-in house, drawn exactly as
  before. Any failure lands here (no map published for
  that world, API unreachable, unparsable document); the
  world still opens.

Without a login (the config fallback with `apikey` +
`userid` filled), the fetch runs on the Api-Token alone,
which the API honours for the token maintainer's own
worlds. The Upworld then has no doors to list (worldlist
needs a session) and keeps its single door for the
configured `worldid`, as in step 1 — and with no session
there is no `worldset` either, so that door enters the
account's world exactly as before.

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

## Step 4 (slice 1) — smart blocks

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
line: `script paused: block runaway: ...`. A script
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
   line should read `map: API - 14 blocks (world N,
   version 1)` with N the world you landed in — and the
   house you see is the same house as step 1, but now it
   **arrived as data**. If the config's `worldid` names
   another world, that is fine now: the log shows
   `map: the map was fetched for world X, but Axon
   put you in world N - fetching the map again for
   world N` and the landed world's map replaces the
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
   `script paused: block treeball1: ...`, the clock
   keeps ticking and the door still opens. Remove the
   script and re-run the SQL to restore the seed.

## Step 5 — meshes, rotation, textures, materials (Dirk named it, 2026-12-25)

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

### Step 5.1 — the ImageDrawLineV fix (2026-12-25)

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

### Step 5.2 — labels behind the camera (2026-12-25)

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

### Step 5.3 — custom meshes rendered black (2026-12-25)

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

### Step 5.4 — the flickering floor (2026-12-25)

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

## Step 6 — light, shadows, sky, normal maps, real textures (Dirk named it, 2026-12-26)

Step 5's world was lit by three small look-shaders and
a flat default. Dirk's step 6, in his words: a skybox,
light and shadow, normal maps, and generated textures
at a high resolution — external textures loaded as
image files allowed. (Point 3 of the same list —
bevels, new primitives, GLB models — and the avatars
are explicitly later; this step does not touch them.)
The rule of step 5 still carries: **the map only names
things** — a sky name, a texture name, a light's
numbers. No shader code, no image data and no file path
ever arrives as map data.

### One sun, with shadows

Every block now draws through **one lighting shader**
(`src/app.c`, in a plain and a water variant — the
water UV wobble kept): a directional sun, an ambient
term, and per-block point lights. What separated the
materials in step 5 is per-draw uniforms of that one
shader now (specular strength/power for metal and
glass, an emissive factor, the normal-map switch), so
matte, metal, glass, emissive and water all live under
the same light.

The sun follows **the time of day** — the system local
time, which is the family timezone the design's world
time means (decision 37). The math is a small pure
module, `src/daylight.c`: the sun rises east at 06:00,
stands highest at 12:00, sets west at 18:00, tilted a
little south; its colour warms as it sinks; the ambient
is a neutral grey by day and a low blue-grey at night,
never pitch black. Every day is an equinox — no season,
no latitude.

**Shadows** come from a shadow map (raylib's own
shadowmap shape, via rlgl): each frame the map's blocks
are drawn once from the sun's point of view into a
2048×2048 depth framebuffer — an orthographic box 96 m
wide around the player — and the lit shader reads it
back with 3×3 PCF filtering. The matrix that casts is
the matrix that looks up, so the two passes cannot
drift apart. Glass and water blocks do not cast (a
solid shadow under glass would be a lie); the ground
plane is a lit model now, so shadows fall on it and
lamps pool on it; the fallback house and the other
participants' capsules stay unlit, as before. At night
the pass sleeps.

### The sky

The sky is a drawn **skybox**: a big sphere around the
camera, shaded from its own direction — a gradient
between the horizon and zenith colours `daylight.c`
picks, the sun's disc and glow, and a procedural star
field that fades in as the day fails. The map names it
with one top-level field:

```json
{"sky": "daynight", "objects": [...]}
```

- `"daynight"` — the cycle above: day gradient, sunset
  warmth, night darkness **with stars**. The default.
- `"space"` — for other regions and planets: a fixed
  black sky, the stars full on, a steady sun from a
  fixed direction, no cycle.

An unknown name falls back to `daynight` with one log
line. The debug line says which sky is overhead:
` - sky: day/night 18:24` (with the clock the sun
follows) or ` - sky: space`. The Upworld and login
scenes keep their own fixed look.

### Block lights

A block can be a lamp, with a `light` object in its
map entry:

```json
"light": {"colour": [255, 200, 130], "intensity": 1.2, "range": 6}
```

`colour` is 0–255 (default a warm `[255, 200, 140]`),
`intensity` 0–4 (default 1; **0 is a light that is
off**), `range` in metres (default 6, clamped
0.5–30). Every field is optional and clamps; a `light`
that is not an object is ignored. The light sits at the
block's centre (plus its script offset) and lights
every lit surface around it — but not its own block:
pair it with the `emissive` material for a lamp that
also *looks* lit. At most **the nearest 8 lights**
burn at once, re-picked per frame; a ninth lamp
further away simply does not light until you walk
closer.

Scripts drive the same values with two new calls
(§4 of the manual): `setLight(r, g, b [, intensity
[, range]])` and `getLight()`, plus `timeOfDay()` —
the local time in hours, `[0, 24)`, the same clock
the sun follows (`now()` counts seconds since world
entry and cannot serve dusk logic). So the porch lamp
now actually lights the porch (§6.3 of the manual),
and a lamp can switch itself on at dusk.

### Textures at 1024, with normal maps

The built-in textures are generated at **1024×1024**
now — step 5's patterns with their measures scaled
×4, so a named texture keeps its look and gains
detail — with mipmaps and trilinear filtering. Each
one also gets a **generated normal map**: the
pattern's brightness is read as a height field and
converted to tangent-space normals by the pure helper
`COMMONS_NORMALFROMHEIGHT` (`src/commons.c`) — brick
mortar sinks, stone stands proud, glass stays nearly
flat. The lit shader perturbs its normals with the
map, rebuilding the tangent frame from the position
and UV derivatives, so cubes, spheres and hand-built
meshes all work without tangents. It is an honest
approximation: the relief follows the pattern (or, for
a photograph, its light and shade), not authored
depth.

### External textures

A texture name that is not built in may be an **image
file**. The lookup runs once per name (hit or miss is
cached) and searches, in order:

1. a `textures/` folder **beside the config file**,
2. a `textures/` folder **beside the executable**,
3. a `textures/` folder in the **working directory** —

`<name>.png` before `<name>.jpg` in each. A file found
under a built-in's name **overrides the built-in**
(drop a photograph in as `textures/brick.png`). The
normal map is `<name>_normal.png|.jpg` in the same
folder; without one, a normal map is generated from
the image. Images over 2048 px in a dimension are
scaled down to fit. The name rules are the parser's:
a texture name is a **plain name, never a path** —
lowercase letters, digits, `-` and `_`, never starting
with `-` or `_`; `../secret`, `a/b`, `Brick` are
refused with one log line and the block draws flat, as
does a clean name no folder answers. The log says when
a file serves: `step 6: texture 'brick' comes from
file ...`.

### The demo seed

`seed/lighting-demo.json` / `.sql` is a third tiny
demo world (the other seeds are untouched): a stone
ground slab and a brick wall under the moving sun, a
lamp post whose lamp switches itself on at dusk and
off at dawn (`timeOfDay` + `setLight`), a metal box
for the sun's glint, a glass box, and a garden lamp
that burns as a plain map light. Load it into its
**own** world, like the mesh demo:

```sh
# set @worldid / @createdby at the top of the .sql first
mariadb yvontaapi < seed/lighting-demo.sql
```

### Live test for step 6 (Dirk's machine)

1. Rebuild as usual (`cmake --build build`). Load the
   lighting demo into a fresh world (above), point
   your account at it, and enter. It is daytime or
   evening by your clock — the demo follows it.
2. **The sun and the sky.** The debug line ends with
   ` - sky: day/night HH:MM` — your local time. The
   brick wall's mortar should sit visibly deeper than
   the bricks when the sun is low; the metal box should
   throw a glint as you walk past; every block throws
   a shadow away from the sun. At noon the shadows are
   short; towards 18:00 they stretch and warm.
3. **The lamp.** The lamp post's label says `lamp off`
   by day. It switches itself on at 17:30 (label
   `lamp on`, the ball warm) and **pools light on the
   ground around it**; the garden lamp at (-6, 4)
   burns all day as a plain map light. To see the
   switch without waiting: the lamp follows
   `timeOfDay()`, so it answers to your system clock.
4. **Night.** Enter after dark (or set the machine's
   clock past 19:00): the sky goes dark **with stars**,
   the world is lit by the ambient and the two lamps,
   and there are no sun shadows. The family home and
   New York behave the same way — every `daynight`
   world follows the clock.
5. **Space.** Give a test world `"sky": "space"` at
   the top of its map (beside `objects`) and re-enter:
   black sky, full stars at any hour, a steady sun.
   The debug line says ` - sky: space`.
6. **Your own texture.** Put a photo as
   `textures/brick.png` beside your `subworlds.conf`
   (a square photo works best), restart the client and
   enter a world with brick blocks: they wear your
   photo now — the log says `texture 'brick' comes from
   file`. Add `textures/brick_normal.png` beside it
   and that is its relief; without it, the relief is
   generated from the photo. A block with
   `"texture": "sand-2"` and a `textures/sand-2.jpg`
   beside the config shows a name that is nobody's
   built-in.
7. What only your screen can judge: everything visual
   — shadow softness and acne, the normal maps' relief
   direction, the star field, whether dusk *feels*
   like dusk. None of it has been rendered on the
   build VM (no raylib, no display); the math, the
   parser and the scripts are pinned by the suite, the
   pictures are yours to verdict.

## Step 8 — collision and gravity (Dirk named it, 2026-12-26)

Step 7 was offered as a rendering night pack (bloom,
emissive maps, fog) and Dirk picked this one instead:
**physics**. (The night pack itself was built later,
as step 7a — see its own section below.) Until now the player was a ghost — the
local prediction integrated x/z and the height never
changed after the spawn, so you walked through every
wall, door and crate the maps draw, and other people's
hearing (Axon's, distance-based) was the only thing
that ever said where you were. Now the player has a
body, in a new pure module, `src/physics.c`: an
axis-aligned box **0.6 m across and 1.8 m tall** (half
extent 0.3 — the same radius Axon's own `MAP_COLLIDE`
uses, so client and server agree how wide a person is;
the eye stays at 1.62 m).

**What it collides with** is what you see: the map's
blocks, at position + script offset. A box block
exactly; a sphere or a mesh by its bounding box (a
mesh's from its own vertices — the parser's `size` only
holds the extents). Without a map, the built-in house's
cubes are the colliders, the same list `APP_DRAWHOME`
draws. Scripts tick before the input update, so the
boxes always carry this frame's offsets: **the sliding
front door is a wall while it is shut, and when it
closes on you it pushes you out** along the smallest
penetration — an exit that would push you under the
world floor is never chosen, so nothing can crush or
trap you.

**The feel, in numbers** (all in `physics.h`): gravity
**24 m/s²** (a game-feel value — real 9.8 feels like
slow motion at walking scale), jump velocity **8 m/s**
with **Space**, apex **≈1.33 m** — onto a crate or a
low roof, never over a house wall; falling capped at
40 m/s; a **step-up of 0.5 m** walks you up curbs and
door steps without jumping, but not up a ledge.
Movement resolves axis by axis (x, then z, then y) in
substeps of at most 0.1 m, so a thin wall blocks even
at run speed on a slow frame. Gravity also keeps
working while the chat is open (no wish, no jump) —
typing is no reason to hover. The intent sent to Axon
gained exactly one thing later the same evening: the
jump flag (below).

**The broadcast now matches — except the door.** This
step shipped with an honest limit: the physics was
local, Axon's broadcast stayed at spawn height,
unblocked by blocks. The Axon-side follow-up landed
the same evening (2026-12-26): Axon compiles the same
blocks, runs the same physics module over them (a
server port with identical constants — the two copies
must stay in sync), and the Space press rides the
movement intent as a jump flag (bit 0 of the intent's
first reserved byte; older Axons ignore it, older
clients never set it). So other participants now see
you standing on the roof, blocked by the crate,
falling off the edge. **One divergence remains:
scripted blocks.** A script's offset lives only in
this client, so here the door slides and pushes you,
while Axon collides against the door's static map
position. Until server-side scripts exist, the door
is the one thing the two sides can disagree about.

### Live test (Dirk's machine)

1. Build as usual and enter the family home. Walk
   into the back wall: you stop at it. Stand in the
   doorway and let the front door close on you: it
   pushes you out instead of swallowing you.
2. Load the step-6 lighting demo (`seed/lighting-demo`,
   world 4) and walk into its brick wall — you stop.
   **Space**-jump onto the metal box (1.2 m), from
   there onto the glass box (1.8 m), then walk off the
   edge: you fall and land on the ground.
3. Walk into the lamp post: even the thin pole blocks
   you now.
4. With Axon rebuilt with the physics step and a
   second client in the same world: jump onto the
   glass box — the other client sees you up there, at
   the right height, and sees you jump and fall. (The
   sliding door is the known exception: it stands at
   its map position for Axon.)

## World choice in the Upworld: doors, and a worldset that makes them real (2026-12-27)

Three commissions in one delivery: everything in
English, a world choice in the Upworld, and — when the
first version of the choice turned out to steer only
the label and the prefetch — the API method and the
doors that make the choice real.

**Everything is in English now.** Every Dutch sentence
in the tree is translated: the login scene and its error
texts, the world scene's status and debug lines
(`map: built-in ...`, ` - sky: day/night HH:MM`,
`script paused: block <id>: ...`), the terminal log
lines (the websocket lifecycle, `slow service:`, the
texture and map lines), the seed's one Dutch label (the
front door is `door` now, in the JSON, the SQL — whose
hash it recomputes itself — and the fixtures that quote
it), the README, the smart-blocks manual's quoted
strings, and the comments that were still Dutch
(websocketclient, packagering, log, the fetch script).
The suite's assertions on those strings moved with them.

**The Upworld has doors now, not a menu.** The first
version listed the account's worlds as text rows over
the scene; Dirk's word was that the Upworld must not
be a normal menu — you choose a *door*. So after a
login asks the API for the account's worlds — the
`worldlist` method (`src/world.c` in the API tree: the
worlds the logged-in account **owns or is a member
of**, ordered by id; a login session is required,
which is exactly what the login scene leaves behind) —
the Upworld draws **one door per world** in a row
across the scene, each labelled with its world's name
and number. The selected door's frame is gold and its
panel lit; your account's current world wears a gold
sphere. **Clicking** a door selects it (a ray from the
orbit camera through the mouse, against the doors'
boxes, nearest hit wins); clicking the selected door,
or **Enter**, steps through it; the **arrow keys**
move the selection too. The configured `worldid`
preselects its door at first; after a visit, the door
of the world you just left is the selected one. The
fetch runs once, right after the login (one more
blocking call while the login frame is up, the
established shape); a failed fetch or an empty list
simply leaves the single configured door, and the
config fallback — which has no session to list or set
with — keeps that single door from the start, entering
the configured world exactly as before. At most nine
doors stand at once; a longer list (the client caps it
at 64 worlds) windows around the selection.

**Stepping through a door sets your world first.**
The landing was never the client's to choose: the
Axon hello carries only `apikey` + `userid`, and the
API's `userresolve` answers with the world on the
account row (`users.worldid`). So the API gained the
missing method: **`worldset`** — a JSON-RPC method
beside `worldlist` that, for the logged-in caller
(session required), sets his own `users.worldid` to a
world he owns or is a member of (role ≠ banned — the
same rule `worldlist` lists by). A non-member world is
refused 1403, an unknown id 1404, a missing session
1401. Stepping through a door now runs, end to end:
click/Enter → `worldset` on the login session (one
blocking call after the frame is drawn, the login
call's shape) → on success the `mapget` prefetch for
the chosen world → hello → WELCOME in the chosen
world, for real. On a refusal the client stays in the
Upworld and the status line carries the API's answer.
The WELCOME still decides the map if it ever names
another world (an account moved mid-flight), with the
one refetch step 3 built.

**Leaving a world no longer freezes.** The same
morning's screenshot showed the client hanging on the
way out of a world: the map teardown printed, the
`[LWS Client] Connection closed` line printed, and
then the window stopped answering. The hang was in
`WEBSOCKETCLIENT_DESTROY`: after sending the BYE it
ran a flush loop of ten `lws_service(..., 10)` calls —
and on Dirk's libwebsockets build a short-timeout
service call can wait for an event instead of
returning when the timeout lapses (step 1.1 measured
one `lws_service(..., 0)` at 24,985 ms), while a peer
that has just closed may never send another event to
wake it. The BYE never needed the flush (it is written
directly with `lws_write`, which is why `SENDBYE`
bypasses the ring), so teardown now writes the BYE and
destroys the context without servicing the socket at
all. A regression check pins it: the protocol test
links the real websocketclient against a fake
libwebsockets (`tests/stubs/`) that counts service
calls, and DESTROY must make zero — with the old loop
restored, exactly that check fails.

**Build fix the same day: `GetMouseRay` is gone in
raylib 6.x.** Dirk's first build of the doors stopped
at `APP_UPDATEUPWORLD`: implicit declaration of
`GetMouseRay`. The doors step had been compile-checked
only against the stub, which declared the old name.
The real headers tell the story: raylib 5.0 has only
`GetMouseRay`; 5.5 made `GetScreenToWorldRay` the real
name and kept `GetMouseRay` as a compatibility define;
the 6.x headers dropped the define — and the raylib
vendored on Dirk's machine is a 6.x master copy
(current master calls itself 6.5-dev), so the old name
no longer exists there. The fix is one shim,
`APP_SCREENRAY` in `src/app.c`, which calls
`GetScreenToWorldRay` on raylib ≥ 5.5 and `GetMouseRay`
below that, guarded by the `RAYLIB_VERSION` macros;
the stub now mirrors the real 5.5 header (version
macros, the true declaration, the compat define), so
the stub check takes the same branch as the real 5.5
build. The doors step's other new calls
(`GetRayCollisionBox`, the `Ray`/`RayCollision`/
`BoundingBox` types, `KEY_LEFT`/`KEY_RIGHT` — 263/262
in both) are unchanged between 5.5 and master.
Verified: all 17 client sources compile `-Wall
-Wextra` warning-free against the real 5.5 headers,
the real master headers and the stub, and the shim's
legacy branch was preprocessor-checked against the
5.0 headers. Suite still 346/346, plain and
ASan/UBSan. The lesson joins step 5.1's: a step that
touches a new raylib call is only verified once it
has compiled against the real headers, never the
stub alone.

## Step 7a — the night pack: bloom, ACES, emissive maps, lit windows, fog, MSAA (Dirk named it, 2026-12-28)

On 2026-12-28 Dirk set the bar for the world: its look
and feel should one day match GTA VI — and named the
ladder's first and fourth rungs to build now. This step
is rung 1's first part (the rendering programme; PBR
materials and SSAO/particles/weather are 7b/7c, later):
the step 7 proposed on 2026-12-26 and not chosen then —
bloom, tone mapping, emissive, fog, MSAA — built now.
(GLB models are rung 2, avatars rung 3 and last;
density is rung 4.)

### Emissive maps, and windows that light up

A block's material may now carry an **emissive map**
beside its diffuse and normal maps: what is bright in
the map glows in the block's own light, whatever the
sun is doing. The strength is the material name's, as
the specular pair was in step 6:

- the **emissive** material burns at full strength
  (1.35) — in its emissive map when it carries one, in
  its own colour otherwise, as before but now added
  over its lit surface instead of replacing it;
- any other material glows only through an emissive
  map, at the frame's **window glow** — a daylight
  answer that is 0 while the day is up, climbs through
  dusk and stands at 1.5 in the deep night (1.2 under
  the `space` sky). A city therefore lights itself as
  the day fails, without any script running.

Two sources serve a block's emissive map:

- **Built in:** the `glass` texture carries one — a
  16×16 grid of window panes, about half lit warm, a
  few lit cool, the rest dark, generated with the same
  deterministic seed as the other patterns. In the
  city maps the glass bands are the towers' windows,
  so New York and Neo York now glow after dark on
  their own. No map changes are needed: any block
  wearing `glass` (or an external texture with its
  own emissive file) takes part.
- **Your own file:** an external texture may bring
  `<name>_emissive.png|.jpg` in the same folder as
  its diffuse file — the `<name>_normal` rule's
  sibling. Unlike the normal map it is never
  generated from the image: a glow guessed from a
  photograph's brightness would light the wrong
  windows. The log says when one serves:
  `step 7a: texture '...' has an emissive map from
  file ...`.

### Fog

The lit shader now lays a **distance fog** over
everything it draws, in the sky's own horizon colour,
on an exp2 curve (0 at the camera, ~0.70 at 100 m at
the default density): a city's far towers soften into
the sky and the world's edge dissolves instead of
ending at the bounds. Under the `space` sky the
horizon is near-black, so fog there is a fall into
darkness. The ground model, the blocks and the water
all fog; the sky itself does not (it *is* the colour
things fog towards), and neither do the other
participants' capsules or the fallback home, which do
not draw through the lit shader.

A map tunes it with one top-level field beside `sky`:

```json
{"fog": 0.02, "objects": [...]}
{"fog": {"density": 0.02}, "objects": [...]}
{"fog": "off", "objects": [...]}
```

A bare number and the object form are the same wish;
the density clamps to 0..0.2 (0 is no fog at all).
Absent, the client default **0.011** serves — a breath
of haze at 30 m, the far side of a city well softened
at 100 m. A value of the wrong shape is ignored with
one log line and the default serves. The debug line
does not change; the fog is just there.

### The post chain: bloom and ACES

The world scene (a map world, as the sky and shadows
already were) now renders into an **HDR scene
target** — a framebuffer built by hand through rlgl,
the shadow map's shape, with a half-float colour
texture — and three small fullscreen shaders finish
the frame:

1. a **bright pass** keeps only what outshines the
   lit world (peak above 1.25: the emissive material,
   the lit windows at night, the sun disc, a hard
   metal glint), downsampled to half size;
2. a **separable blur** ping-pongs that between two
   half-size targets, twice across and down, the
   second pair at double radius;
3. the **composite** adds the glow back over the
   scene and runs the sum through the **ACES filmic**
   curve at exposure 1.15 — highlights roll off
   instead of clipping, and night reads as night
   with colour in it.

Labels and the HUD never enter the chain; they draw
after the composite, crisp and unbloomed. The debug
line says which target the chain stands on:
` - post: hdr` (or ` - post: 8-bit`).

**The fallback ladder** is the shadow fallback's
shape — each rung costs exactly one log line and the
world keeps drawing:

- HDR target does not complete → an **8-bit** target
  serves (bloom and ACES still apply; the glow's
  headroom is what is lost);
- blur targets do not complete → **ACES alone**
  (bloom strength 0);
- no scene target, or a post shader does not compile
  → the world **draws direct**, exactly as step 6
  did — the fog and the emissive maps still apply,
  since they live in the lit shader, not the chain.

### MSAA

The window now asks for **MSAA 4x**
(`FLAG_MSAA_4X_HINT`, set before the window opens; a
hint — a machine that cannot give it runs without,
and nothing of ours can see the difference to log).
It smooths everything drawn straight to the window:
the login and Upworld scenes, and the world itself
whenever the post chain could not stand. One honest
limit: the post chain's scene pass renders into its
own target, and rlgl offers **no multisample render
target** in either raylib line this client builds
against (5.5 and master checked) — inside the chain,
the ACES composite is the finish and edges are the
target's own. The day a raylib grows a multisample
render texture, the scene target is where it lands.

### Live test for step 7a (Dirk's machine)

1. Rebuild as usual (`cmake --build build`) and enter
   New York (v2 or the modern map) **after dark** (or
   set the machine's clock past 19:00). The debug line
   should end with ` - post: hdr`. The towers' glass
   bands should be **lit windows** now, warm panes in
   a grid, and the neon and emissive signs should
   **bloom** — a soft halo, not a smear. By day
   (before ~17:00) the same bands are plain glass
   again: the windows follow the clock, like the
   lamps of step 6.
2. **Fog.** Look down a long street: the far towers
   soften into the sky's colour instead of ending in
   a hard silhouette, and the city's edge dissolves.
   Walk towards them — the haze thins as you close
   in; it is distance, not a veil over the screen.
3. **Your own glow.** Drop a dark image with a few
   bright shapes as `textures/<name>_emissive.png`
   beside a matching diffuse and give a block that
   texture name: at night the shapes glow and bloom.
4. **The fallback.** Nothing to force by hand — if
   the log ever says the HDR target or the chain did
   not stand, the world still draws; the picture is
   step 6's, plus fog. What only your screen can
   judge: whether the bloom's weight and the ACES
   curve make dusk *feel* like the night pack
   promised. The constants (threshold 1.25, bloom
   0.65, exposure 1.15) are one-line changes in
   `APP_POSTCOMPOSITE` / the composite shader if your
   eye wants them elsewhere.

## What this is not yet

No avatars or GLB, no world editing. Smart blocks are
slice 1 (see step 4
above for what is deliberately later). A map still
cannot bring its own shaders, and its textures are
names — the built-ins, or image files that live beside
the client, never in the map (step 6). All of that is
later steps, in the order Dirk names them.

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
  fetches the map on the login's session. The world
  choice added `worldlist` on the same session, with its
  parser beside the others and the `APICLIENTWORLD` rows
  the Upworld's doors are built from; the doors step
  added `worldset` the same way (stage 5), with its own
  parser.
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
  `APP_DRAWMAP`). Step 6 replaced the three look-shaders
  with one unified lit shader (plus a water variant)
  and added the shadow-map pass, the skybox, the
  per-frame point-light collection and the
  external-texture file cache here.
- `src/daylight.c/.h` — new in step 6: the pure
  time-of-day → sun/sky module (sun direction, sun and
  ambient colours, horizon/zenith, star visibility for
  an hour/minute, plus the fixed `space` sky). No raylib
  dependency, so the suite pins it directly.
- `src/physics.c/.h` — new in step 8: the pure local
  body — an AABB player (0.6 × 1.8 m) moved through a
  list of collision boxes with axis-separated
  resolution, substepping, a 0.5 m step-up, gravity,
  jumping and a push-out pass for blocks that move into
  the player. No raylib or map dependency (app.c builds
  the box list from the blocks), so the suite pins it
  directly.
- `third_party/quickjs/` — the vendored QuickJS engine
  (2024-01-13, MIT — see its `LICENSE` there).
- `seed/familyhome-map.json` / `seed/familyhome-map.sql` —
  the family home as data (step 3): the map document and
  the SQL that publishes it as a world's version 1.
- `seed/newyork-mesh-demo.json` / `.sql` — step 5's demo
  world: the converted prism mesh with brick texture and
  a turning script, a water plane, a glass box, an
  emissive sphere. Its own world, not the family home.
- `seed/lighting-demo.json` / `.sql` — step 6's demo
  world: a stone ground and brick wall under the moving
  sun, a lamp post that switches itself on at dusk
  (`timeOfDay` + `setLight`), a metal box, a glass box
  and a garden lamp that burns as a plain map light.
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
  copied from Brains. Step 5.2 added the pure
  `COMMONS_POINTINFRONT` guard to commons, 5.3 the
  `COMMONS_MESHCOLOURS` helper, and step 6 the pure
  `COMMONS_NORMALFROMHEIGHT` heightfield→normal-map
  converter.
- `tests/test_protocol.c` — the protocol checks, copied with
  the helpers from the Aura protocol step.
- `tests/stubs/raylib.h` — a declarations-only stub used for
  headless compile checks where raylib is not installed.
  Never link against it. `tests/stubs/raymath.h` is its
  companion for the three matrix helpers step 5 uses.
  Step 6 extended the raylib stub with the image/texture/
  material functions at their real 5.5 signatures and
  added `tests/stubs/rlgl.h` for the shadow framebuffer
  calls (with the 5.5 quirk noted in it: `rlLoadFramebuffer`
  takes no arguments). The doors step added the ray types
  (`Ray`, `RayCollision`, `BoundingBox`, `GetMouseRay`,
  `GetRayCollisionBox`) and `KEY_LEFT`/`KEY_RIGHT`, and a
  second stub beside them: `tests/stubs/libwebsockets.h`
  + `lwsstub.c`, a fake libwebsockets the protocol test
  links the real websocketclient against (the test
  target's includes put `tests/stubs` first for it; the
  real client build never sees it).

Style follows Dirk's C conventions, as in the API, Axon and
Brains: `FILENAME_FUNCTIONNAME` capitals, one typedef struct
per file group named after the file, `#pragma once`, the
properties variable is `v`, opening brace on its own line,
lowercase config keys without underscores.

## Verified here (build VM, no raylib, no display)

- `tests/test_protocol.c`: **346/346 checks pass**, in a plain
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
- All seventeen client sources compile with
  `gcc -std=c11 -Wall -Wextra` against the stub raylib
  header (extended in step 5 with the model/mesh/material/
  texture/shader declarations, plus a stub raymath.h;
  step 6 added the image/texture functions and the rlgl
  stub) and the real libwebsockets/cJSON headers: **zero
  warnings** (miniaudio's implementation unit included;
  the vendored QuickJS sources build with `-w`, as
  third-party code — and under ASan but not UBSan, whose
  nonnull-argument checks upstream QuickJS trips).
  Step 5.1 added the stronger check the stub cannot
  give: all seventeen sources also compile warning-free
  against the **real** `raylib.h`/`raymath.h` headers
  (raysan5 master and the 5.5 release) — that is the
  check that would have caught the `ImageDrawLine`
  signature bug before it reached Dirk's machine, and
  the stub's declarations were re-verified against the
  real header line by line at the same time. Step 6
  repeated that check for every new call it uses
  (the rlgl framebuffer set, the image/texture loaders,
  `SetShaderValueMatrix`) against 5.5 and master.
- The CMake build itself was exercised here with a stub
  raylib config package (the VM has no raylib): configure
  plus the `test_protocol` target build and run, plain
  and `-DSUBWORLDS_ASAN=ON`. Step 5's suite was built and
  run with the direct gcc line (the same sources and
  flags the CMake test target uses), plain and
  ASan/UBSan: 198/198 both ways. Step 6's suite ran all
  four routes — the direct gcc line, the strict
  two-group build (our sources at `-Wall -Wextra`,
  QuickJS at `-w`), the ASan/UBSan build and the CMake
  route — 286/286 in each. (Step 8's counts are in its
  own bullet below: 311/311, and the world choice's
  below that: 332/332, then 346/346 with the doors,
  worldset and the teardown regression.)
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
- Step 6 added to the suite (73 new checks): the map
  parser's new fields — `"sky": "space"` read, an unknown
  sky falling back to daynight, the sky read even without
  an `objects` array; the `light` object (full, defaults,
  clamping at both ends, a non-object `light` ignored, a
  short colour keeping the defaults); and the texture-name
  rules — a clean unknown name kept as an external
  candidate with no texture, path-like names (`../secret`,
  `a/b`, `a..b`), uppercase, a leading `-`/`_` and an
  overlong name all refused with the name dropped. The
  daylight module is pinned across the day: midnight (sun
  below the horizon, no daylight, stars full), 06:00 (sun
  due east on the horizon), noon (sun highest, full
  daylight, warmest-neutral colour), 18:00 (sun due west,
  sunset warmth in the green/blue channels), and the
  `space` sky (fixed sun, stars full, no cycle). The
  normal-map converter is pinned: a flat heightfield gives
  the flat normal (128, 128, 255) at every pixel, strength
  0 flattens any field, a height ramp rising in +x tilts
  the normals −x, and one rising per row tilts them +y.
  The script light API is pinned end to end: the porch
  lamp of manual §6.3 **verbatim** — its map entry and
  script through the real parser and engine, the light
  declared off, on at intensity 1.6 on approach, off again
  on leave — plus `setLight` clamping, the argument-count
  guard, `getLight`'s round-trip and empty array, and
  `timeOfDay()` inside `[0, 24)`. The lighting demo seed
  was run through the real parser and engine here: 7
  blocks, the dusk lamp switching itself on when the
  (real, evening) clock said so, the garden lamp burning
  at its map values, nothing paused; and the older seeds
  re-checked unchanged — family home 14 blocks, mesh demo
  4, New York v2 166.
- Step 8 added to the suite (25 new checks): the physics
  resolver pinned directly — a wall stops a running
  player at its face; a thin wall on slow frames still
  blocks (the substepping leaves no tunnel); a fall
  lands on a crate top and rests; walking off the edge
  drops to the floor; a vanished support drops him too;
  a 0.4 m curb is stepped up, a 0.6 m ledge blocks; the
  sliding door glides into a standing player in small
  steps and every frame ends with him outside it, on
  the floor, shoved in its travel direction; a jump
  tops out inside the documented apex band (1.2–1.45 m)
  and lands back; a ceiling bonks the jump short. The
  whole suite ran the direct gcc line, the ASan/UBSan
  build and the CMake route — 311/311 in each — and all
  seventeen client sources compile warning-free against
  the stub headers and the real raylib 5.5 and master
  headers (step 8's one new call, `IsKeyPressed(KEY_SPACE)`,
  needed `KEY_SPACE` added to the stub, with raylib's
  real value 32).
- The world choice added 17 checks: the `worldlist`
  response parser pinned to the API source's own shape
  (world.c's rows through the real envelope — two worlds
  with names and public flags read back, an empty list as
  a success, an entry without a numeric id skipped, the
  list capped at the caller's array, and the session-less
  1401 with its stage), and the preselection lookup
  (`APICLIENT_WORLDFINDINDEX`: found, not found, empty
  list, NULL list). The method itself was verified live
  here against the real API + a real database: refused
  without a session (1401), the owner sees his world, a
  stranger does not, and after `worldmemberadd` the
  member does.
- The doors step added 14 checks: the `worldset`
  response parser pinned to the API's shape (the
  confirmed worldid read back; the 1403 and 1404
  refusals with their stage; a non-JSON answer as -1),
  and the **teardown regression** — the real
  websocketclient linked against the fake libwebsockets
  in `tests/stubs/` (which answers CREATE with an
  established connection and counts calls): DESTROY
  writes a BYE, destroys exactly one context, and makes
  **zero** `lws_service` calls; restoring the old flush
  loop makes exactly that check fail. The API side is
  pinned in the API's own suite (31/31, phase 4) and a
  live smoke run: a member's `worldset` moves his row
  and `userresolve` then returns the new world, a
  non-member is refused. The suite is now **346/346**
  in the plain, ASan/UBSan and CMake routes; the doors'
  rendering and clicking are Dirk's screen to prove,
  like the rest of the window.
- Step 7a added 23 checks (**369/369** in the plain,
  ASan/UBSan and CMake routes, zero warnings): the map
  parser's `fog` field — absent leaves the wish unset,
  a bare number and the object form read as the
  density, `"off"` stores a negative density, 99
  clamps to 0.2 and −1 floors to 0, a wrong-shaped
  value (a word, an empty object, a string density) is
  ignored whole with the blocks intact, and the fog is
  read without an objects array, like the sky; the
  daylight answer's **window glow** (0 at noon and at
  09:00, 1.5 at midnight, ~1.12 at the 18:00 sunset,
  the space sky's steady 1.2); and the **fog curve**
  itself (`DAYLIGHT_FOGFACTOR`, the lit shader's twin:
  0 at the camera and at density 0, ~0.70 at 100 m at
  the default density, monotonic in distance and
  density, >0.99 by 300 m). Every new raylib/rlgl call
  and value the step uses was checked against the real
  headers of both lines before it was written — the
  emission map's unit (5, from the real MaterialMapIndex
  in 5.5 and master), raylib's map binding in the real
  `rmodels.c` (a material's maps bind to their own
  texture units; the location table fills only
  texture0..2, so the shader's texture5 sampler is set
  by hand, the shadow map's pattern), the half-float
  pixel format and the raw rlgl texture loader, the
  render-texture and rectangle shapes, and
  `FLAG_MSAA_4X_HINT`'s value — and all seventeen
  client sources compile warning-free against the stub
  headers (extended with exactly those declarations)
  and against the real 5.5 and master headers. The
  shaders themselves are strings: their GLSL was
  reviewed assembled, but nothing here renders — the
  bloom's weight, the ACES curve and the lit windows
  are Dirk's screen to verdict, like every picture
  before them.

## Only Dirk's machine can prove

- The real build against the real raylib, the window, and
  everything rendering: the Upworld scene, the home, the
  capsules and labels. **Rendering is not proven here** —
  there is no raylib and no display on the build VM.
- **Step 7a's pictures, whole and entire** (see its live
  test above): whether the post chain stands on the real
  driver (` - post: hdr` on the debug line), the lit
  windows coming up at dusk in New York, the bloom's
  weight on the neon, the ACES curve's night feel, and
  the fog softening the city's edge. The parser, the
  curves and the call shapes are pinned here; no frame
  has been rendered on this VM.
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
  other — is for the live test in the step 5 section.
- **Step 6's rendering, whole and entire**: the unified
  lit shader has never run on a GPU here, the shadow map
  has never been drawn into, the skybox never seen. The
  daylight math, the parser's new fields, the name rules,
  the normal-map converter and the lamp scripts are
  pinned by the suite; whether the shadows sit right
  (no acne, no peter-panning), the normal maps' relief
  leans the right way, dusk looks like dusk, the stars
  read as stars, and a photo dropped into `textures/`
  lands on the blocks — that is the live test in the
  step 6 section, on Dirk's screen.
- **Step 8's game feel**: the resolver is pinned by the
  suite (walls, landings, the door push, the jump arc),
  but whether gravity at 24 m/s² and a 1.33 m jump *feel*
  right, whether the step-up reads as a step and not a
  teleport, and whether the door's push feels like a
  push — that is the live test in the step 8 section,
  on Dirk's machine, with his hands on the keys. Also
  unproven anywhere: what a second participant's client
  makes of you standing on the glass box — Axon's
  broadcast now carries the height (see Step 8), so
  this is a live two-client check, not a known gap.
- **The doors on screen**: log in with an account
  that owns or belongs to more than one world (e.g. give
  your normal account a membership in Stefan's world 2
  with `worldmemberadd`, or create a second world): the
  Upworld should show a door per world, preselect the
  configured `worldid`'s door, follow the arrows and the
  mouse (one click selects, a second click on the same
  door steps through), and the gold sphere should sit
  over your account's current world. Stepping through
  another world's door should land you in *that* world
  this time — `worldset` moved your account first —
  with that world's map drawn; and leaving a world with
  Esc should return to the Upworld promptly (the
  teardown freeze of 2026-12-27, fixed above).

## Known limits (not defects)

- **Names of people already present.** Axon tells a joiner
  who arrives later, not who was already there (the
  presence-on-join gap, Dirk 2026-12-22: "leave it for now").
  A participant who was in the world before you shows as
  `participant <id>` until he speaks or rejoins; his capsule
  and position are correct from the first movement update.
- **Own position is a prediction.** Axon owns the real
  position; the client integrates the same intent with
  Axon's own numbers (walk 1.6, run 4.5 m/s) so the camera
  moves without waiting for the server. Step 8 grows the
  prediction up with collision and gravity against the
  client's own map (the blocks), so walls stop *you* —
  and since the Axon physics follow-up (2026-12-26) the
  server runs the same physics over the same blocks, so
  the broadcast agrees — except for scripted blocks,
  whose offsets only exist here (see Step 8).
- **Setting your world needs the login session.** The
  doors can only move your account (`worldset`) when
  you logged in; the config fallback (a config carrying
  both `apikey` and `userid`) has no session, so its
  single door enters the account's world as it stands —
  the row only changes through a login, or a maintainer
  setting it directly. A door whose `worldset` the API
  refuses (the world was deleted, or your membership
  ended, between the list and the click) leaves you in
  the Upworld with the refusal on the status line; you
  are never landed somewhere you did not choose.
- **Login is one blocking call.** Pressing Enter draws the
  "Logging in..." frame first, then the window waits for the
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
