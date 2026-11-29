# CatMascot

A tiny, fully local 3D cat mascot that lives at the bottom edge of the KDE desktop.
She idles at the bottom edge, reacts while you type, dances and sings along to whatever is playing
on your speakers, sleeps when things are quiet, and takes requests ("dance", "jump",
"walk", "sleep"…).

Native C++20 + OpenGL. No Electron, no browser engine, no network, no microphone, no
account. Measured footprint on the target laptop: **~59 MB PSS** (shared libraries
included), smooth 60 fps on an Intel UHD 620.

![CatMascot icon](packaging/icons/catmascot-256.png)

## Features

- **Transparent, always-on-top overlay** anchored to the bottom of the screen; everything
  around the cat is click-through, so it never blocks your work.
- **Idle life**: perched on the bottom edge — breathing body bob, hip weight shifts, head
  glances and mouse tracking, arm sway, hand/foot fidgets, and periodic paw waves and
  full-body stretches. Limbs keep the model's authored A-pose; gestures use small FK rotations.
- **Typing reactions**: she leans in, looks down at the keys and bobs with your typing
  rhythm, plus short local quips driven by what you type (greetings, bugs, thanks, questions, "dance", "jump", "sleep"…). No LLM,
  no keystrokes leave the machine.
- **Music reactions**: detects program audio on the default output (sink monitor), dances
  to the beat, throws floating notes, occasionally sings.
- **Sleep** after three minutes of quiet, instant wake on input.
- **Walk / run / jump** animations from the rigged model, plus deliberate easter-egg
  commands.
- **Lightweight and private**: C++/OpenGL, ~5 MB of GPU texture memory, no network calls.

## Install (Arch / KDE Plasma, XWayland)

```bash
cd ~/Projects/catmascot
./scripts/install.sh
```

This builds the binary, installs it to `~/.local/opt/catmascot`, adds the App menu entry,
icons and the login autostart file, and links `~/.local/bin/catmascot`.

### Enable typing reactions (one-time, needs sudo)

Wayland deliberately forbids applications from observing the keyboard. CatMascot uses a
narrow udev `uaccess` rule so the **logged-in desktop user** can read keyboard events:

```bash
sudo ~/Projects/catmascot/scripts/enable-typing-sense.sh
```

This grants the active local session read access to `/dev/input/event*` keyboards only.
Remove `/etc/udev/rules.d/70-catmascot-input.rules` (and reload udev) to revoke it at any
time. Music reactions work without this step.

## Use

- Start: **CatMascot** in the App menu, `catmascot`, or it starts automatically at login.
- **Drag** the cat horizontally; the position is remembered.
- **Scroll** over the cat to resize it (0.75–1.25×), remembered.
- **Right-click** the cat for pause, typing/music toggles, size, always-on-top, autostart
  and quit.
- **Left-click** for a little reaction.

### Commands

Anything you can do from the menu is also scriptable; a second invocation talks to the
running instance over a local socket:

```bash
catmascot --status
catmascot --say "hello from the shell"
catmascot --dance
catmascot --sing
catmascot --jump
catmascot --walk
catmascot --sleep
catmascot --wake
catmascot --pause
catmascot --resume
catmascot --toggle     # hide/show
catmascot --quit
```

Typing these words also works: `dance`, `sing`, `jump`, `walk`, `sleep`, `wake`.

## Configuration

`~/.config/catmascot/config.ini`:

```ini
x_frac=0.5          # horizontal centre (0..1 of the screen)
zoom=1.0            # 0.75 .. 1.25
typing=1
music=1
always_on_top=1
clickable=1
# model=/path/to/other.glb
```

Changes made in the menu are written back immediately.

## How it works

- **Window**: GTK3 + `GtkGLArea` under XWayland (`GDK_BACKEND=x11`), with an RGBA visual,
  per-pixel alpha, `_NET_WM_STATE_ABOVE`, and an X11 input shape so only the cat's body
  receives clicks. HiDPI is handled with `GDK_SCALE=2` on this 1.75× desktop.
- **3D**: the rigged `cat.glb` is parsed with `cgltf`; vertices are GPU-skinned with 32
  joint matrices; the baked base-color texture is box-filtered to 1024 px. Four clips
  (Walking, Running, Power Spin Jump, All Night Dance) are sampled and blended.
- **Animation**: walk/run/jump/dance/sing play the model's original baked clips. A small
  procedural upper-body layer adds breathing, hip weight-shift, head glances/look-at, arm
  sway, paw waves, stretches, foot taps and sleep. Limbs stay in the authored rest/A-pose:
  the skirt/apron is skinned to the legs, so
  synthetic sits tear the cloth, and IK wrists flip the accessory-heavy hands. Hips root
  motion is stripped; the app owns placement and jump height.
- **Senses**: `/dev/input` keyboards via `libevdev` + `xkbcommon`; output audio via
  `parec` on `@DEFAULT_MONITOR@`, with RMS/bass/beat/BPM analysis (512-point FFT,
  adaptive onset threshold).
- **Text**: speech bubbles and note particles are Pango/Cairo textures composited in GL.

## Build

```bash
make -j            # build/preview, build/senses_test, build/catmascot
make check         # reaction table self-test
```

Visual harnesses:

```bash
GDK_BACKEND=x11 DISPLAY=:1 build/preview --shot /tmp/cat.png --clip All_Night_Dance --time 2
GDK_BACKEND=x11 DISPLAY=:1 build-anim/anim_preview --mode typing --time 3 --shot /tmp/typing.png
```

Dependencies (Arch packages): `gtk3`, `libepoxy`, `libevdev`, `xkbcommon`, `cairo`,
`pango`, `mesa`, `ffmpeg`/`paplay` only for the optional audio test. Vendored:
`cgltf`, `stb_image`, `stb_image_write`, `glm` (see `third_party/`), all permissively
licensed.

## Uninstall

```bash
./scripts/uninstall.sh                 # keeps the typing permission
./scripts/uninstall.sh --purge-input-rule   # also removes the udev rule
```

## Notes and limitations

- The window must run through **XWayland**: native Wayland toplevels cannot position
  themselves at the screen edge or make themselves click-through.
- No lip-sync: the rig has no jaw/morph targets, so "singing" is performed with the body,
  head, dance clip and floating notes.
- The mascot reacts to any sustained program audio, including videos; that is intentional.
- The model `cat.glb` is the user's asset and is not redistributed with this repository.
