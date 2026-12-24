# Yvonta Subworlds — client, steps 1–2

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

## What this is not yet

No avatars or GLB, no smart blocks or JavaScript, no
world editing, no maps from the API, one world choice in
the Upworld. All of that is later steps, in the order
Dirk names them.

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
  Never link against it.

Style follows Dirk's C conventions, as in the API, Axon and
Brains: `FILENAME_FUNCTIONNAME` capitals, one typedef struct
per file group named after the file, `#pragma once`, the
properties variable is `v`, opening brace on its own line,
lowercase config keys without underscores.

## Verified here (build VM, no raylib, no display)

- `tests/test_protocol.c`: **87/87 checks pass**, in a plain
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
  useridissue 1403.
- All thirteen client sources compile with
  `gcc -std=c11 -Wall -Wextra` against the stub raylib header
  and the real libwebsockets/cJSON headers: **zero
  warnings** (miniaudio's implementation unit included).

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

## Known step-1/2 limits (not defects)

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
  you yet — Axon with a loaded map will correct the server
  side; step 1 loads no map.
- The `worldid` config key labels the Upworld doorway only.
  The world you land in is your API account's `worldid`, as
  with every Axon client.
- **Login is one blocking call.** Pressing Enter draws the
  "Inloggen..." frame first, then the window waits for the
  API's answer (15 s timeout worst case, a second or two
  locally). Simple and honest for a local stack; a network
  thread is a later step's luxury.
- **The login session is not logged out on exit.** The
  sessionid simply dies with the process memory, like
  EgoLink's client; the API session remains until it
  expires there.
