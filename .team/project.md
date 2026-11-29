# CatMascot — project context pack

## Product
A single, lightweight desktop 3D cat mascot for KDE Plasma (Wayland) that lives at the
bottom edge of the screen. It idles there, looks around, reacts while the user types
(paw-typing pose + speech bubbles), dances/sings along to any audio playing on the
default output, sleeps when idle, and can walk/run/zoom on command. Fully local and
offline; no cloud, no telemetry, no microphone.

Target machine: Arch Linux, KDE Plasma 6.8 Wayland, Intel UHD 620, 15 GB RAM.
Hard budget: < 150 MB RSS total, < 2% CPU idle, 60 fps while dancing.

## Stack (fixed)
- C++20, built with the system `g++` (16.x).
- GTK3 (C API) + `GtkGLArea` for the window; `libepoxy` for OpenGL 3.3 core.
- Window runs through **XWayland** (`GDK_BACKEND=x11`): a Wayland toplevel cannot
  position itself, while X11 gives per-pixel alpha, always-on-top, bottom anchoring and
  an input shape (click-through where nothing is drawn). Verified working.
- `cgltf` (glTF/GLB), `stb_image`/`stb_image_write`, `glm` — all vendored in `third_party/`.
- `libevdev` + `xkbcommon` for global typing; PipeWire/PulseAudio `parec` for sink-monitor
  audio; Pango/Cairo render speech bubbles/notes into GL textures.
- No other dependencies. No network at runtime.

## Build / test
```
make -j                 # build/preview, build/senses_test (later build/catmascot)
make preview
make senses_test
make check              # reactor selftest
```
`build/preview` is the visual harness: renders the cat with a chosen clip and can write a
PNG without needing the compositor:
```
GDK_BACKEND=x11 DISPLAY=:1 build/preview --shot /tmp/out.png --clip 3 --time 1.2 --size 600x800
```
It supports `--alpha`, `--yaw <deg>`, `--model <path>`, `--loop`, and keys 1–4 to switch clips.

## Hard rules
- Main thread owns every GTK and OpenGL call. Worker threads only push POD events into
  mutex-protected queues; never call GTK/GL from them.
- GL context must be current for every Renderer call; create/upload/free on the main thread.
- RAII, no raw `new`/`delete`, no exceptions escaping threads, no global mutable state.
- `-Wall -Wextra` warning-free. UTF-8 everywhere.
- Keep the frame loop non-blocking: no sleeps or file I/O on the GTK main thread.
- Never modify the original `/home/dani/Downloads/cat.glb`; use `assets/cat.glb`.

## Coordinate + GL conventions
- Units are meters, Y up. Character is ~1.7 m tall, feet at y=0, faces +Z (verify visually;
  if the back is shown, rotate 180° around Y).
- glm is column-major: upload matrices with `glm::value_ptr` and `transpose = GL_FALSE`;
  GLSL uses `uModel * vec4(pos, 1.0)`.
- `glm::quat` is (w,x,y,z); glTF stores (x,y,z,w). Convert explicitly. Multiply quats in
  the same order as matrices (parent * child).
- Local = T * R * S. Global = parentGlobal * local.
  Skinning: `inverse(meshGlobal) * jointGlobal * inverseBind`.
- glTF joint/weight accessors may be u8/u16 (normalized for weights). Use cgltf read helpers.
- Textures in this GLB are PNG buffer views, not URI files. Base color is sRGB; normal and
  metallic-roughness are linear. Free CPU pixel buffers after GL upload.
- Animation interpolation is LINEAR in this asset; still handle STEP and CUBICSPLINE
  (triplet in/value/out — use the middle value). Rotations use shortest-path slerp.
- Alpha: clear to (0,0,0,0) for the overlay; straight-alpha blending
  (`GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA`) for effects and shadow.

## Asset facts (cat.glb, verified)
- Blender glTF 4.5.51 export, 1 mesh `output_unwrapped`, 34 nodes, one skin with 32 joints,
  Mixamo bone names (`mixamorig:Hips`, `Spine`, `Head`, `LeftArm`, `LeftForeArm`, `LeftHand`,
  legs/feet). No jaw, no ears, no tail, no morph targets → no lip sync; sing with body,
  head and floating note particles.
- Bounds: x ±0.456, y 0..1.70, z ±0.215 (rest pose). Material `BakedMaterial`, doubleSided,
  baseColor + normal + metallicRoughness textures.
- Four clips, all LINEAR, 72 channels / 24 animated nodes:
  - Running 0.633 s
  - Walking 1.033 s
  - `_360_Power_Spin_Jump` 3.033 s
  - `All_Night_Dance` 8.167 s
- Root motion exists on Hips: Dance x 0.05..1.11 m, Jump z up to 2.12 m, Walk/Run small
  drift. In-app playback MUST strip Hips translation X and Z (keep Y) for all clips unless
  the app deliberately translates the whole model. Add the jump height procedurally.

## Animation design
- Clip playback with crossfade (0.25–0.5 s) between poses; per-node slerp/lerp.
- Procedural layer after clip sampling: breathing (spine), head look-at (clamped),
  idle sway, breathing, glances/look-at, FK paw waves/stretches, arm sway, foot taps,
  typing lean-and-bob, sleep slump. No limb IK. Hand skin weights are repaired at load
  (hand-region accessory weights -> LeftHand/RightHand) and wrist cuffs reparented to forearms.
- **No synthesized sit.** The skirt/apron is skinned to the legs; bending the legs into a sit
  tears the cloth, and the Mixamo hand chain has accessory children, so IK wrists flip the
  palms. The idle/typing/sleep states therefore keep the authored rest/A-pose limbs and only
  animate hips/spine/neck/head (breathing, hip weight-shift, head look, typing bob).
- Typing: no arm IK. Lean the spine in, pitch the head down toward the keys, and bob the
  torso/hips with the keystroke rhythm; the model's hands stay relaxed at her sides. Bubbles
  carry the reaction.
- Music: stand and play `All_Night_Dance` (strip root drift), speed 0.9–1.15 modulated by
  level, every 4th beat add a subtle hip/arm accent, occasional spin/jump on big drops.
  Back to the authored idle after ~4 s of silence.
- Sleep after 3 min without typing/audio; slow breathing and head droop; wake instantly.
- Walk/Run/dance/sing play the original clips; walk/run face ±90° (direction of travel).
  Jump plays the flip clip in place with a procedural 0.30 m hop; the app widens the camera
  during Jump so the horizontal flip fits.

## Planned layout
```
src/main.cpp        GTK window, input shape, menu, tick, mode machine, wiring
src/model.*         cgltf load, skeleton, clips, sampling            [unit core-3d]
src/render.*        GL resources, skinned draw, shadow, readback     [unit core-3d]
src/anim.*          state machine, blending, procedural layers, IK   [unit anim]
src/overlay.*       bubbles + floating notes (Pango/Cairo -> GL)     [unit ui]
src/keys.*          evdev/xkb global typing                         [unit senses]
src/audio.*         parec monitor + beat/level analysis             [unit senses]
src/react.*         keyword/cadence reactions                       [unit senses]
src/config.*        ini config, paths, singleton socket             [unit ui]
src/ipc.*           unix-socket control (quit/pause/say/mode)       [unit ui]
tools/preview.cpp   model/render visual harness                     [unit core-3d]
tools/senses_test.cpp  keys/audio/react CLI harness                 [unit senses]
assets/cat.glb      the rigged model (15 MB)
scripts/            install, udev rule, autostart
```

## Runtime facts
- `DISPLAY=:1`, `GDK_BACKEND=x11` reaches the running XWayland. `spectacle` can capture the
  composited screen (3000x2000) for verification. KDE scale is 1.75 but XWayland clients get
  physical pixels; the app uses `GDK_SCALE=2` and a 360x620 physical window (cat ~440 px).
- `/dev/input/event*` is root:input 0660 and NOT readable by the user yet. `scripts/enable-typing-sense.sh`
  installs a udev `uaccess` rule; until then KeyListener must degrade gracefully.
- `parec --device=@DEFAULT_MONITOR@ --format=s16le --rate=16000 --channels=1` works (PipeWire 1.6).
- Do not leave test processes or windows running. Use `timeout`.
