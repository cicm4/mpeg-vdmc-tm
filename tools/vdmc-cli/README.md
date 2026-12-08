# vdmc

`vdmc` wraps the MPEG V-DMC test model binaries. Build the C++ tools first,
including the `vdmcTrimCrop` target for `trim`, `crop`, and `probe`.
From the repository root, build the wrapper with Cargo.

```sh
cargo build --release --manifest-path tools/vdmc-cli/Cargo.toml
tools/vdmc-cli/target/release/vdmc --help
```

## Usage

```text
vdmc [--bin-dir DIR] trim -i INPUT -o OUTPUT [-ss TIME] [-to TIME] [-t TIME]
vdmc [--bin-dir DIR] crop -i INPUT -o OUTPUT --crop-bbox BOX
vdmc [--bin-dir DIR] probe -i INPUT
vdmc [--bin-dir DIR] encode|decode|metrics [ARGS...]
```

`trim` requires at least one time flag. `crop` requires a bounding box.
Both accept time and box flags together. `probe` accepts the same selection
options and reports the selection without creating output files. Use
`vdmc trim --help`, `vdmc crop --help`, or `vdmc probe --help` for the full
flag list. For `encode`, `decode`, and `metrics`, `--help` goes to the C++
binary.

```sh
vdmc trim -i 'mesh_%04d.ply' -o 'trim_%04d.ply' -ss 1.5 -t 2 -r 30000/1001
vdmc crop -i 'mesh_%04d.obj' -o 'crop_%04d.obj' \
  --tex-in 'tex_%04d.png' --tex-out 'crop_%04d.png' \
  --crop-bbox -1,-2,-3,1,2,3 --output-start 0
vdmc probe -i 'mesh_%04d.ply' --start-frame 10 --frame-count 60 -r 30 -to 1
vdmc --bin-dir build_x86/bin encode --help
```

Keep input and output mesh extensions the same. For textured meshes, supply
both texture patterns or use `--drop-materials`. OBJ textures must be written
in the same directory as the output OBJ.

## FFmpeg-style flags and C++ mapping

The wrapper forwards values as supplied. The C++ tool parses time, frame
rate, and bounding box values.

| `vdmc` flag | `vdmcTrimCrop` argument |
| --- | --- |
| `-i`, `--input` | `--srcMesh=PATTERN` |
| `-o`, `--output` | `--dstMesh=PATTERN` |
| `-ss`, `--ss` | `--ss=TIME` |
| `-to`, `--to` | `--to=TIME` |
| `-t`, `--duration` | `--duration=TIME` |
| `-r`, `--fps` | `--framerate=RATE` |
| `-y`, `--overwrite` | `--overwrite=1` |
| `--tex-in` | `--srcTex=PATTERN` |
| `--tex-out` | `--dstTex=PATTERN` |
| `--start-frame` | `--startFrameIndex=N` |
| `--frame-count` | `--frameCount=N` |
| `--crop-bbox` | `--crop-bbox=xmin,ymin,zmin,xmax,ymax,zmax` |
| `--crop-per-frame` | `--cropPerFrame=1` |
| `--output-start` | `--dstStartFrameIndex=N` |
| `--drop-materials` | `--dropMaterials=1` |
| `probe` subcommand | `--probe=1` |

## Binary lookup

1. `--bin-dir DIR` before the subcommand.
2. `VDMC_BIN_DIR` in the environment.
3. `./build/Release/bin` relative to the current working directory.
4. Directories on `PATH`, in order.

If `--bin-dir` or `VDMC_BIN_DIR` supplies the directory, the requested
binary must exist there. The wrapper inherits standard input, output, and
error streams and returns the C++ process's exit code. A signal exit returns
`1`.
