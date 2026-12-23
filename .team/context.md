# CatMascot — task context

## Goal
Ship a working, installed desktop mascot: cat.glb rendered as a transparent always-on-top
overlay at the bottom edge of the KDE desktop, reacting to global typing and to music playing
on the machine, light in memory. (Originally fully offline; since 2026-12-23 the user wants
LLM chat through gateway.dream-team.works, see README "Chat gateway".) User asked explicitly for Rust or C++ for the
3D backend → C++20 (Rust toolchain absent).

## Current state (final)
- All units complete. Installed at `~/.local/opt/catmascot`, launcher/icon/autostart installed,
  app runs transparently at the bottom edge (360x620 physical, 3/4 camera, feet grounded).
- Final idle pose: the model's authored A-pose limbs with procedural hips/spine/head sway.
  No limb IK (the skirt apron is skinned to the legs and tears under a synthetic sit; IK wrists
  flipped the accessory-heavy hands). Walk/run/jump/dance/sing use the original clips. Clock
  timers (sleep/fidget/auto-sing) are seeded on the first frame. Mode label is `idle`.
- Audit fixes applied: safe GL teardown on a lost single-instance race; atomic flock single-instance
  lock; 25 ms IPC reads; deferred config writes; forced GDK_BACKEND=x11; build-tree model path;
  `--run` exposed. Idle ~5.5% of one core at 30 fps, PSS ~73 MB.
- **Typing permission (udev uaccess rule) is NOT installed yet.** Music/idle/CLI work; global
  typing is the only remaining setup step (`sudo scripts/enable-typing-sense.sh`, then restart).

## Decisions
- C++20 for the whole 3D core and app; no Rust toolchain installed and GTK3 window proven.
- GTK3 overlay via XWayland, not Electron/Qt/WebKit: transparency + positioning + input shape
  work today at ~90 MB baseline.
- Native skinning + animation (cgltf + glm), not a game engine.
- No jaw/tail bones → "singing" = dance + head/body performance + floating notes + bubbles.
- Bubbles rendered with Pango/Cairo into GL textures.
- All reactions are local keyword/cadence heuristics; no LLM calls.
- Hips root translation X/Z stripped; app owns horizontal placement and jump height.

## Contracts (fixed headers)
- `src/model.h` — Model, Node, LocalTRS, Clip, ClipChannel, Primitive, SkinVertex, TextureData.
- `src/render.h` — Renderer, CameraSettings.
- `src/keys.h` — KeyListener, KeyEvent.
- `src/audio.h` — AudioMonitor, AudioStatus.
- `src/react.h` — Reactor, Reaction, ReactionKind.
- `src/anim.h` — Animator, AnimInputs, MascotMode, AnimCommand.
- `src/overlay.h` — Overlay, OverlayGlyph.
Headers may only be extended by the lead. Report mismatches in the worker report.

## Window sizing (decided, verified)
The KDE desktop runs at scale 1.75, but XWayland clients get 1× physical pixels. The app
sets `GDK_SCALE=2` before `gtk_init` unless already set, so it renders crisply at 2×.
Default window: **360×620 physical (180×310 logical)** at bottom-center of the monitor
work area (bottom edge free; KDE panel is at the top). The visible cat is ~440 px tall
(~22% of the 2000 px screen), with the remaining top area transparent headroom for
speech bubbles. Mouse wheel over the cat scales it 0.75–1.25× (persisted; the camera keeps the
bottom of the view anchored to the screen edge at every zoom). Input shape:
~110×210 logical around the cat, everything else click-through.
Camera framing: eye (0,1.27,4.2), target (0,1.12,0), fov 32°, so the 1.7 m cat sits
bottom-anchored with bubble space above. Bubbles are rendered at physical resolution
(deviceScale=2); head anchor comes from the animator's world head position projected
with the same camera.

## Work units
| unit | worker | scope | status |
|---|---|---|---|
| core-3d | done | src/model.cpp, src/render.cpp, tools/preview.cpp | **done**, commit d5b50ae |
| senses | done | src/keys.cpp, src/audio.cpp, src/react.cpp, tools/senses_test.cpp | **done**, commit d79011e |
| config/ipc | lead | src/config.*, src/ipc.* | done + audit hardening |
| anim | done | src/anim.cpp + tools/anim_preview.cpp | **done**, final pose/timers |
| overlay | done | src/overlay.cpp + tools/overlay_test.cpp | **done**, commit 5f12bb6 |
| ui | done | src/main.cpp | **done**, installed; audit fixes |
| install | lead | scripts, icon, desktop entry, autostart, udev, verification | installed; typing rule pending user sudo |

## Anim review notes (lead, current build)
- All 8 modes render, skin finite, update 0.05–0.06 ms. Sit/typing/sleep are waist-up at the screen
  edge (hips dropped 0.55, grounded look); dance/sing/walk/jump are full-body and fill the frame.
- Idle motion is real (0.5% pixel change over 1.5 s), not frozen.
- PENDING TUNING: typing paws sit too high/central (read as covering the mouth); lower + widen the
  targets after the worker report. Sleep slump could be deeper. Do not block UI integration on this.

## Core-3d notes (verified by lead)
- Front view confirmed at yaw 0; cat faces +Z. Preview determinism and alpha verified
  (corner alpha 0, center alpha 1); 4 clips render correctly.
- `Model::sampleClip` is faithful (keeps root motion) — the animator must strip Hips X/Z.
- Base color is downsampled 2048→1024 at upload and the unused normal/MR maps are skipped:
  GPU footprint ~5 MB. Preview PSS measured 58.7 MB (RSS 112 MB), well within budget.
- Icon generated from the rendered head at `packaging/icons/catmascot-{16..512}.png`.

## CLI / IPC contract (for the ui unit)
Every invocation with a command first tries the running instance; if none is listening it
launches the UI (then applies the command). No arguments while running → send `poke`.
Commands: `--background`, `--quit`, `--toggle`, `--pause`, `--resume`, `--say <text>`,
`--dance`, `--sing`, `--sleep`, `--wake`, `--jump`, `--walk`, `--status`.
IPC socket: `$XDG_RUNTIME_DIR/catmascot-<uid>.sock`, one command line per connection,
one-line reply (`ok`, `hidden`, `visible`, `paused`, `status ...`, `bye`). `IpcServer`
must be started only after confirming no live instance; `ipcSend` returns false when
absent. Config lives at `$XDG_CONFIG_HOME/catmascot/config.ini` (keys `x_frac`, `zoom`,
`typing`, `music`, `always_on_top`, `clickable`, `model`); autostart toggling writes
`$XDG_CONFIG_HOME/autostart/catmascot.desktop` (see `Config::setAutostart`).

## Verification commands
```
make -j
GDK_BACKEND=x11 DISPLAY=:1 timeout 30 build/preview --shot /tmp/opencode/pv_dance.png \
  --clip All_Night_Dance --time 2.0 --size 600x800
build/senses_test --react-selftest
build/senses_test --audio --seconds 3
```
Lead verifies PNGs visually, screenshots the composited overlay with spectacle, measures RSS
and CPU, and runs the typing test after the udev rule is installed.

## Open items
- **Only remaining:** the user must run `sudo scripts/enable-typing-sense.sh` once; then restart
  the app (or toggle Typing reactions) so KeyListener rescans the newly ACL'd keyboards.
- Optional polish, not blocking: typed "run" still maps to Walk (CLI `--run` reaches the Running clip).
