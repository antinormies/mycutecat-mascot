# CatMascot — worker rules

Read `.team/project.md` (inlined by ds-worker) for the full context pack.

- Language: C++20. GTK3 C API, GtkGLArea, OpenGL 3.3 core via libepoxy.
- Build: `make -j` (or `make preview`, `make senses_test`). Must stay warning-free with `-Wall -Wextra`.
- Do not add dependencies beyond `third_party/` (cgltf, stb_image, glm) and the pkg-config packages already in the Makefile.
- Do not edit shared headers (`src/model.h`, `src/render.h`, `src/keys.h`, `src/audio.h`, `src/react.h`) or another unit's files. Report contract changes instead.
- Main thread owns GTK and GL; worker threads only enqueue plain data.
- Runtime is fully offline: no HTTP, no telemetry, no cloud calls.
- All GL resources are created/used/destroyed on the main thread with the context current.
- Verify with the exact commands in the brief before reporting. Report real output, not expectations.
- Keep files under ~800 lines where practical, split helpers into new .cpp/.h files only inside your unit's scope.
