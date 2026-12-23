Builds `assets/cat.glb`: `python3 anims2.py out.glb` (needs numpy, about 12 s).
`v5.glb` (mesh and face shapes), `rig.npz` (bones and weights) and the images (textures) are its inputs; most are not in git.
`anims.py` and `anims2.py` hold the body clips, `engine.py` the pose maths, `writeglb.py` the export.
