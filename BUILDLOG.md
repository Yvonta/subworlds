# Subworlds — build log

Started 2026-12-24. The client's steps 1–8 and the
2026-12-27 work (English sweep, Upworld doors +
`worldset`, exit-freeze fix, the GetMouseRay shim) are
documented in the README's step sections and its
"Verified here" notes; this log starts with step 7a,
the first step built after it was opened.

## 2026-12-28 (late) - Bug fix: map meshes never reached the GPU

Found live by Dirk while testing two converted worlds
(the 1993 REND386 Dactyl Nightmare and a VRML version of
it): every mesh block was invisible - in the PLG world,
in the VRML world, and in the step 5 mesh demo itself
(the Flatiron showed its label and nothing else), while
boxes and spheres drew normally. The map data was never
at fault: the client parser kept every block, and the
debug line counted them.

Cause: `APP_BUILDMODELS` builds a map mesh by hand and
hands it to `LoadModelFromMesh`. raylib uploads the
GenMesh* family itself, but `LoadModelFromMesh` only
wraps the struct - on raylib 5.5 and on master alike -
so a hand-built mesh keeps vboId 0 on every buffer and
DrawMesh draws nothing. The bug dates from step 5; it
stayed hidden because every verification since then was
parser-level and nothing ever rendered a mesh in a test.

Fix: one call, `UploadMesh(&mesh, false)`, after the
hand-built mesh's arrays are copied in APP_BUILDMODELS
(a no-op on an already-uploaded mesh, so it is safe on
both raylib lines Dirk builds against). The stub raylib
header gained the declaration. Suite still 369/369;
app.c compiles warning-free against the stub headers.
Only a live rebuild proves the render itself - Dirk's
Flatiron test is the check.

## 2026-12-28 - Step 7a: the night pack (bloom, ACES, emissive maps, lit windows, fog, MSAA)

Commissioned by Dirk the same day he set the visual
bar (the world's look and feel should one day match
GTA VI) and ordered the ladder: rendering first,
GLB models next (his own preparation), density after,
avatars last. This is rung 1's first part — the step 7
proposed on 2026-12-26 and not chosen then; 7b (PBR +
image-based lighting) and 7c (SSAO, particles, weather)
remain later steps of the same programme.

Built:

- **Emissive maps** in the lit shader: a material's
  emission map (raylib's map unit 5 — the real
  MaterialMapIndex, checked in the 5.5 and master
  headers; raylib binds a material's maps to their own
  units but fills only the texture0..2 sampler
  locations, so the shader's `texture5` location is
  set by hand, the shadow map's pattern). Per-draw
  strength: the `emissive` material at 1.35; any other
  material through its emissive map at the daylight
  answer's new **window glow** (0 by day, 1.5 at deep
  night, 1.2 under `space`). The built-in `glass`
  texture carries a generated pane grid (~48% warm,
  ~7% cool lit) — the city maps' windows light at
  dusk with no map change. External textures may bring
  `<name>_emissive.png|.jpg` beside the diffuse file;
  never generated from the image.
- **Fog** in the lit shader: exp2, colour = the
  daylight horizon, density from the map's new
  top-level `fog` field (number / `"off"` /
  `{"density": n}`, clamped 0..0.2, wrong shapes
  ignored with one log line) or the client default
  0.011. `DAYLIGHT_FOGFACTOR` is the curve's C twin
  for the suite.
- **Post chain**: the world scene renders into a
  hand-built rlgl framebuffer (the shadow map's
  shape) — half-float colour target, 8-bit fallback,
  none at all as the last rung, one log line each.
  Bright pass (threshold 1.25, soft knee) → separable
  5-tap blur ping-ponged between half-size targets
  (two iterations, second at double radius) →
  composite: scene + bloom × 0.65 through the ACES
  filmic fit at exposure 1.15. Labels and HUD draw
  after the chain; the debug line gains ` - post: hdr`
  (or `8-bit`). Emissive and fog live in the lit
  shader, so they survive every fallback rung.
- **MSAA**: `FLAG_MSAA_4X_HINT` before `InitWindow`.
  Honest limit, stated in the code and the README:
  rlgl has no multisample render target in 5.5 or
  master, so the hint smooths the direct-drawn scenes
  (login, Upworld, and the world when the chain could
  not stand); inside the chain the ACES composite is
  the finish.

Verification: suite **369/369** (23 new checks: fog
parsing, window glow, the fog curve) in the plain,
ASan/UBSan and CMake routes, zero warnings; all 17
client sources compile warning-free against the test
stub (extended only with declarations copied from the
real headers) and against the real raylib 5.5 and
master (6.5-dev) headers. Nothing rendered here — no
raylib, no display on the build VM; the NYC night
look is Dirk's screen to verdict. Nothing pushed.
