# CatMascot — task context

## Goal
Ship a working, installed desktop mascot: cat.glb rendered as a transparent always-on-top
overlay at the bottom edge of the KDE desktop, reacting to global typing and to music playing
on the machine, fully offline, light in memory. User asked explicitly for Rust or C++ for the
3D backend → C++20 (Rust toolchain absent).

## Current state
- Platform de-risked: GTK3 + GtkGLArea with RGBA visual, `GDK_BACKEND=x11`, bottom placement,
  keep-above over maximized Chrome, input shape, GL 4.6/Mesa on UHD 620. Prototype triangle works.
- Project skeleton, vendored deps, shared headers and Makefile in place (no implementation yet).
- Model inspected; facts are in `.team/project.md`.
- Typing permission (udev uaccess rule) not installed yet; will be done by the lead at install.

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
Headers may only be extended by the lead. Report mismatches in the worker report.

## Work units
| unit | worker | scope | status |
|---|---|---|---|
| core-3d | (dispatch) | src/model.cpp, src/render.cpp, tools/preview.cpp | queued |
| senses | (dispatch) | src/keys.cpp, src/audio.cpp, src/react.cpp, tools/senses_test.cpp | queued |
| anim | — | src/anim.cpp/h + preview integration | blocked on core-3d |
| ui | — | src/main.cpp, overlay.cpp, config.cpp, ipc.cpp | blocked on core-3d/anim |
| install | lead | scripts, desktop entry, autostart, udev, verification | later |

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

## Open questions
- Exact overlay size/position: start 460x640 at bottom-center, tune against the 3000x2000 screen.
- Whether the typeable device set needs hotplug rescanning (nice-to-have).
