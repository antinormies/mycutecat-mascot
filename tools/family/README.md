# Rigging a family model

The family window needs `assets/family/mother.glb` and `assets/family/daughter.glb` with a skeleton.
These tools add one to a static GLB. A standing sculpt needs its arms a little away from the body and
its legs visible. A config without leg joints means a seated one: hips and hands then stay in place.

```bash
npm i --prefix /tmp/meshopt meshoptimizer        # once, outside the repo
export MESHOPT=/tmp/meshopt/node_modules/meshoptimizer/index.js
node tools/family/simplify.mjs in.glb tools/family/daughter.json /tmp/work
python3 -I tools/family/rig_static.py in.glb tools/family/daughter.json /tmp/work assets/family/daughter.glb
```

Needs node, python3 with numpy, and ImageMagick. `daughter.json` describes one sculpt in its own
units: joints, limb capsules, trunk split, hair colour, eyes and mouth (`mouth` for one sculpted open,
`closedMouth` for one sculpted shut). `mother.json` describes the seated mother. Copy and edit one of
them for another model.

Check the result without a window:

```bash
make family_stage
build/family_stage --daughter assets/family/daughter.glb --faces 1 --out /tmp/face    # blink and mouth
build/family_stage --daughter assets/family/daughter.glb --measure 1                  # jumps, foot slide
build/family_stage --daughter assets/family/daughter.glb --play zoomies --shots 0.5,1.5 --out /tmp/play
build/family_stage --mother assets/family/mother.glb --daughter assets/family/daughter.glb --soak 1
```
