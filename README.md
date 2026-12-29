# CatMascot

A small 3D cat-girl mascot that lives at the bottom edge of the KDE desktop. She chats with
you, acts out her replies with her whole body and face, dances on the beat of whatever is
playing, can be petted and picked up, and sleeps when things are quiet.

Native C++20 + OpenGL. No Electron, no browser engine, no microphone. Everything runs locally
except chat, which goes to one configured gateway and can be switched off.

![CatMascot icon](packaging/icons/catmascot-256.png)

## Features

- **Transparent, always-on-top overlay** anchored to the bottom of the screen; everything
  around the cat is click-through, so it never blocks your work.
- **Chat**: double-click her (or `catmascot --chat`) and write. The reply streams in, is cleaned
  up, and is performed live: gestures, expressions, gaze, lip movement and speech bubbles.
- **Body language**: 33 body clips and 51 face shapes, blended with live gaze, blinking, ear
  twitches, nods, 16 emotions and text-driven lip-sync.
- **Touch**: stroke her head to pet her, drag to carry her, click to poke her.
- **Music**: finds the tempo, dances on the beat, picks one of seven styles that fits the
  energy (sway, ballet, cute, groove, idol pop, hip-hop, headbang), and sings now and then.
  Her head, ears and tail follow the beat too, and notes float up. Speech is told apart from music: she listens instead of dancing.
- **Mother and daughter** (optional): a mother sits on her log, and her daughter runs around the
  bottom of the desktop. The daughter plays with the others, never with you: she pets the cat,
  plays tag, says boo, dances, jumps, and runs back to tell her mother. While you type, chat with
  or touch the cat, she leaves the cat to you. Drag either of them to move her; scroll or
  right-drag up and down to resize. Their small talk is local, so nothing goes online.
- **Typing reactions**: she types along calmly, with short local quips. Keystrokes never leave
  the machine.
- **Idle life**: looks around, follows the mouse, stretches, gets bored, then falls asleep after
  three minutes of quiet.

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
- **Left-click** for a little reaction, **double-click** to talk to her (Esc closes the box).
- **Stroke** her head with the mouse, without clicking, to pet her.

### Commands

Anything you can do from the menu is also scriptable; a second invocation talks to the
running instance over a local socket:

```bash
catmascot --status
catmascot --chat                      # open the text box
catmascot --ask "how are you?"        # talk to her from the shell
catmascot --act ballet                # ballet, hiphop, idol, wave, laugh, heart, bow, shrug, think, ...
catmascot --emotion happy             # happy, sad, shy, smug, sleepy, ...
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
catmascot --family toggle   # mother and daughter: on, off, toggle, talk, status
catmascot --family play tag # start one of the daughter's games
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
chat=1              # talk through the gateway
chatter=0           # 1: she may start talking herself (uses credits)
family=1            # mother and daughter
mother_x=0.07       # where she sits, 0..1 of the screen width
mother_lift=0       # height above the bottom edge, 0..1 of the screen height
mother_zoom=1.0     # 0.5 .. 2
daughter_zoom=1.0   # 0.5 .. 2
# mother_model=/path/to/mother.glb
# daughter_model=/path/to/daughter.glb
# gateway_url=https://gateway.dream-team.works
# model=/path/to/other.glb
```

Changes made in the menu are written back immediately.

### Chat gateway

The key is read from `~/.config/catmascot/gateway.key` (one line, `chmod 600`) or from
`CATMASCOT_GATEWAY_KEY`. The key's app client needs a language model routed in the gateway
console. Each reply uses gateway credits.

Sent: your message, the last few messages of the chat (kept in memory only), what she is doing,
music on/off with tempo and energy, and the rough time of day. Never sent: keystrokes, window
titles, screen contents, track names. With `chatter=1` she may comment on music or petting by
herself, at most every 5 minutes and 30 times a day.

## How it works

- **Window**: GTK3 + `GtkGLArea` under XWayland (`GDK_BACKEND=x11`), with an RGBA visual,
  per-pixel alpha, `_NET_WM_STATE_ABOVE`, and an X11 input shape so only the cat's body
  receives clicks. HiDPI is handled with `GDK_SCALE=2` on this 1.75× desktop.
- **3D**: `cat.glb` is parsed with `cgltf`; 16 parts are GPU-skinned with 41 bones, and the face
  shapes are blended on the CPU (`src/model.cpp`, `src/render.cpp`).
- **Animation** (`src/anim.cpp`): crossfades body clips by priority (held, petted, gesture,
  conversation, typing, music, idle) and layers gaze, emotion, blinking and lip-sync on top.
- **Family**: `src/family_window.cpp` gives each of them a window, `src/play.cpp` picks the
  daughter's games, `src/family.cpp` runs the conversations from `src/smalltalk.cpp`, and
  `src/human.cpp` moves the bodies without any clips: springs, leg
  IK, gaze and speech. Models come from `assets/family/`; whoever is missing is left out. See
  `tools/family/README.md` to rig one.
- **Mind**: `src/brain.cpp` streams from the gateway, `src/reply.cpp` turns any reply (tags,
  `*actions*`, Markdown, JSON) into clean cues, `src/director.cpp` performs them.
- **Senses**: `/dev/input` keyboards via `libevdev` + `xkbcommon`; output audio via
  `parec` on `@DEFAULT_MONITOR@`, with a 512-point FFT; `src/rhythm.cpp`
  tracks tempo and beats and separates music from speech and noise.
- **Text**: speech bubbles and note particles are Pango/Cairo textures composited in GL.

## Build

```bash
make -j            # build/preview, build/senses_test, build/catmascot
make check         # reaction table self-test
```

Visual harnesses:

```bash
GDK_BACKEND=x11 DISPLAY=:1 build/preview --shot /tmp/cat.png --clip Cute_Dance --time 2
make stage && build/stage --script "act wave; emotion happy; wait 1; shot /tmp/wave.png"
```

Dependencies (Arch packages): `gtk3`, `libepoxy`, `libevdev`, `xkbcommon`, `cairo`,
`pango`, `mesa`, `curl`, `json-glib`, `ffmpeg`/`paplay` only for the optional audio test. Vendored:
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
- She speaks in bubbles; there is no voice.
- Her eyes follow the mouse only where XWayland can see it, which is mostly over X11 windows.
- Music detection was tuned on synthetic songs and short voice clips; odd material can fool it.
- The models in `assets/` belong to their owners; no licence to reuse them is given here.
