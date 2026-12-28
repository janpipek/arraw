# arraw

A RAW processing engine and application for photographers — a library first,
with a Qt desktop application and a command line over it.

> **This branch is a ground-up rebuild.** Much of what
> [`docs/desired-features.md`](docs/desired-features.md) describes is not
> implemented here yet. Today the engine reads images (including RAW), develops
> them from the camera's own colour into a linear Rec.2020 working space, and
> writes them back out. Exposure, tone controls and white balance are implemented;
> defaults include a gentle highlight roll-off. Camera orientation, arbitrary
> rotation, flips and cropping are applied during development.

## Building

Requires CMake 3.21+, a C++20 compiler, **Qt 6.10**, **LibRaw** (`libraw-dev`
on Ubuntu, `libraw-devel` on Fedora) and **exiv2** 0.28 or newer (`libexiv2-dev`
on Ubuntu, `exiv2-devel` on Fedora). LibRaw is required rather than optional, so
that every build decodes a RAW identically — see
[ADR 005](docs/adr/005-raw-import-through-libraw.md); exiv2 is, so that every
build reads the same capture information — see
[ADR 028](docs/adr/028-exif-is-read-through-exiv2-into-a-typed-struct.md).
**lensfun** (`liblensfun-dev` and `liblensfun-data-v1` on Ubuntu, `lensfun-devel` on Fedora)
provides lens profiles; it is optional in a development build and required in a Linux release
([ADR 050](docs/adr/050-lens-corrections-are-a-stage-between-noise-reduction-and-the-chain.md)).

The built-in merges (panorama, focus stack) run **Hugin's tools** (`hugin-tools` on Ubuntu,
`hugin` on Fedora), **enblend** and **enfuse**; they are optional and found in the folders the tools file lists, then
on the `PATH` (see
[ADR 063](docs/adr/063-external-tools-run-on-exported-frames-and-their-result-is-imported.md)).
The tests that run them skip without them; Linux CI sets `ARRAW_REQUIRE_MERGE_TOOLS=1`.

```bash
just build     # configure and build (Debug)
just test      # build and run the suite
just format    # clang-format owns mechanical formatting
just fixtures  # regenerate the committed test fixtures (needs uv)
```

On Windows, see [`docs/development.md`](docs/development.md).

### Fedora package

```bash
just rpm         # build the RPM and SRPM from committed HEAD into dist/fedora
just rpm-smoke   # install it in a clean Fedora 44 container and check it runs
sudo dnf install "dist/fedora/$(cat dist/fedora/BINARY_RPM)"
```

`just rpm` needs `rpm-build`, `rpmlint` and the build dependencies (it lists
what is missing), and builds committed HEAD. The package installs `arraw-ui`
and `arraw-cli`, and adds arraw to the file manager's "Open With" for the RAW
formats it opens, JPEG, PNG, TIFF and folders; see
[ADR 046](docs/adr/046-the-rewrite-ships-a-fedora-rpm-and-opens-from-the-desktop.md).

For containerized agent sessions, `just sandbox-build` builds an image with the
Linux build dependencies and developer tools, and `just sandbox` opens it in this
checkout; see [ADR 016](docs/adr/016-a-sandboxed-dev-container.md).

## Using

```bash
arraw-cli --help                          # the commands that exist
arraw-cli export *.arw -o out/            # render a shoot, JPEG by default
arraw-cli export photo.dng -o out/ --format png --bit-depth 16
arraw-cli export photo.arw -o out/ --format dng                 # linear DNG, RAW only
arraw-cli export photo.arw -o out/ --format tiff --encoding camera-linear --bit-depth 32
arraw-cli export photo.arw -o out/ --exposure -0.5 --temperature 3200   # RAW only
arraw-cli export photo.arw -o out/ --rotate 2.5 --crop-aspect 3:2
arraw-cli export photo.arw -o out/ --rotate 90 --crop 0.1,0.2,0.8,0.9
arraw-cli export photo.arw -o out/ --device gpu --gpu-backend vulkan   # no CPU fallback
arraw-cli info photo.arw                  # includes the snapshots of its sidecar and their IDs
arraw-cli export photo.arw -o out/ --snapshot 2   # render the settings of snapshot 2 (see `info`)
arraw-cli tool list                       # external tools: Hugin panorama, enfuse focus stack, your own
arraw-cli tool run hugin-panorama a.arw b.arw c.arw   # frames go to Hugin; a linear DNG comes back
arraw-cli gpu-test                        # check the GPU backend works on this machine
```

Interactive CLI output uses restrained color, aligned status labels, and a camera accent in the main help. Redirected output and JSON remain plain. Set `NO_COLOR` (or `TERM=dumb`) to disable terminal decoration. On Windows, color requires a console with virtual terminal processing enabled.

On Linux the command line needs no display: it runs on its own headless Qt
platform, which reaches Vulkan through the driver alone but has no OpenGL.
`export` uses it whatever `QT_QPA_PLATFORM` says, unless `--gpu-backend opengl`
is given, which honours `QT_QPA_PLATFORM=xcb` or `wayland`; `gpu-test` honours
it always. `ARRAW_DISABLE_GPU=1` keeps it off the graphics stack entirely.

`export` develops on the GPU when it can. `--device auto` (the default) creates
one device for the whole batch; if there is none, or it is a software
rasteriser (llvmpipe, lavapipe, WARP; accept one with `--allow-software`), or
`ARRAW_DISABLE_GPU` is set, it warns once and exports the batch on the CPU. A
photograph the GPU fails on is retried on the CPU with a warning. `--device gpu`
never falls back: it fails instead, and combined with `ARRAW_DISABLE_GPU` it is
a usage error. With `--gpu-backend opengl`, `auto` is `gpu`: OpenGL needs a
display's platform, and a process cannot fall back from one that will not load.
`--device cpu` loads no graphics stack. `--gpu-backend` picks the API (`vulkan`, `opengl`, `d3d11`, `d3d12`, `metal`), and one line per batch says
which device was used (silenced by `--quiet`).

The desktop app (`arraw-ui`) renders its preview on the GPU when it can, uploading
the photograph once, and on the CPU otherwise; the status bar says which, and
why not the GPU when it fell back (tooltip). `ARRAW_DISABLE_GPU` (any value but
empty or `0`) forces the CPU, for comparison or a broken driver, as it does for the
command line; unset, it means "GPU when available". `ARRAW_PREVIEW_DEVICE=cpu` still
does the same in the app only, but is deprecated and will be removed. Software
rasterisers are not used for the preview.

`arraw-ui [path]` opens a photograph or folder. Without a path, it reopens the
last photograph and its folder. If that file is gone, it opens the remembered
folder; if neither exists, it starts empty. Opening a folder without photographs
remembers that folder without retaining a file from the previous one.

Inputs are files rather than directories; your shell expands the wildcards.
Every input is attempted, so one bad frame does not abandon an overnight batch.
See [ADR 006](docs/adr/006-the-command-line.md) for the full contract.

Tone flags are `--exposure`, `--contrast`, `--shadows`, `--highlights`,
`--blacks`, `--whites`, and `--filmic-highlights`. `--base-look ID` picks the
base look under them (`linear` or `standard`; `--help` lists the offered ids).
A RAW with no sidecar starts on `standard`, other files ignore the flag, and an
unknown id is a usage error. Colour flags are
`--white-balance as-shot|custom`, `--temperature`, and `--tint`. Specifying
temperature or tint implies custom white balance; combining either with an
explicit `as-shot` is an error. Custom with neither value retains the applied
white balance for RAW images. Temperature and tint require RAW input.

Geometry flags:

| Flag | Value |
|---|---|
| `--rotate` | Any finite clockwise angle in degrees, relative to camera orientation |
| `--flip-horizontal`, `--flip-vertical` | Boolean flags, in final upright axes |
| `--crop` | `auto` or normalised upright `left,top,right,bottom`, e.g. `0.1,0.2,0.8,0.9` |
| `--crop-aspect` | `free`, `original`, or `width:height`, e.g. `3:2` or `2:3` |

Resize flags, applied after the crop:

| Flag | Value |
|---|---|
| `--resize` | `N` is the long edge in pixels, `WxH` is a box to fit inside, `N%` is a scale factor (`12.5%` is fine). A bare number is the long edge. Default: full size |
| `--allow-upscale` | Let `--resize` enlarge past the photograph's own size; by default it only shrinks |
| `--resize-filter` | `lanczos` (default, sharper, with slight ringing at hard edges) or `bilinear` (softer, never rings) |

Rotation is split into the nearest quarter-turn and a straighten remainder
within ±45°: `--rotate 100` gives 90° plus 10°, and `--rotate -20` gives 0°
plus -20°. Full turns wrap. At exact half-quarter-turns, the reduced angle rounds away
from zero: 45° gives 90° minus 45°, and -45° gives 270° plus 45°.

Crop edges describe the final upright frame, regardless of argument order;
they are not a sequence of crop and rotation commands. Aspect is a remembered
constraint, not a substitute for crop edges. With an automatic crop, the renderer
chooses the largest valid rectangle at the requested aspect. A sidecar's
explicit crop is carried with the content when the flags rotate or flip it; a
`--crop` frees the aspect unless `--crop-aspect` is given too, and a pair that disagrees is
reshaped to the aspect, not refused. Crops that
would include empty corners shrink around their centre, moving only when no
positive-size rectangle fits there. Source pixels are never modified.

Quarter-turns, flips and pixel-aligned crops preserve developed samples exactly.
Fractional rotations and crops use bilinear interpolation in linear colour with
premultiplied alpha. Continuous crop dimensions are floored to whole output
pixels, with a minimum of one pixel per axis. Resizing is applied last,
after the crop (see `--resize`).

The desktop app offers **Edit → Settings…** (the application Settings menu on macOS).
The Processing tab selects Automatic, CPU only, or a detected hardware GPU for previews
and exports. Preferences use Qt's native `QSettings` storage and take effect after restart.
A selected GPU that is unavailable falls back to CPU; the preview device label explains why.
`ARRAW_DISABLE_GPU` (or the deprecated `ARRAW_PREVIEW_DEVICE=cpu`) overrides the saved
preference for that session.

To trace development performance, enable the `arraw.timing` Qt logging category:

```sh
QT_LOGGING_RULES="arraw.timing.debug=true" just gui 2>timing.log
# The same category works in the CLI:
QT_LOGGING_RULES="arraw.timing.debug=true" just cli export photo.dng -o out/
```

Traces show monotonic milliseconds since startup, begin/end events, elapsed milliseconds,
unique span IDs, parent IDs, and preview/export request IDs. They cover processing plans,
CPU stages, GPU context creation, uploads, individual GPU passes and submission waits,
readback, preview pyramids, display conversion, and export writing.
Nested durations include their children; do not add them together. Cached stages may be
absent. These are host elapsed times, not GPU hardware timestamps; tracing itself adds
logging overhead. Output goes to Qt's diagnostic stream (normally stderr), is disabled by
default, and does not change CLI stdout or its JSON documents. Explicitly enabling timing
alongside `--log-format json` mixes debug traces with diagnostic JSON on stderr.

## Layout

- `include/` — the public API
- `src/core/` — the engine
- `src/app/` — the Qt application
- `src/cli/` — the command line
- `src/platform/headless/` — the command line's display-free Qt platform (Linux)
- `docs/adr/` — why each hard-to-reverse choice was made
- `docs/desired-features.md` — the feature brief, from a photographer's view
- `docs/development.md` — platform-specific build notes
- [Photo development reference](docs/photo-development.md) — pipeline equations, colour spaces and photographic controls ([PDF](docs/photo-development.pdf))

## Licence

Copyright (C) 2026 Jan Pipek

arraw is free software: you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation, either version 3 of the License, or (at your option) any later
version — **GPL-3.0-or-later**.

This program is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A
PARTICULAR PURPOSE. See the [GNU General Public License](LICENSE) for more
details.

### Third-party components

arraw links libraries under their own terms, all compatible with GPL-3.0-or-later:

| Component | Licence | Used for |
|---|---|---|
| [Qt 6](https://www.qt.io/) | LGPL-3.0-or-later | Application framework, image codecs |
| [LibRaw](https://www.libraw.org/) | LGPL-2.1 / CDDL-1.0 | RAW decoding |
| [exiv2](https://exiv2.org/) | GPL-2.0-or-later | EXIF reading (later also metadata writing) |
| [lensfun](https://lensfun.github.io/) | LGPL-3.0 | Lens profiles (optional); its database is CC BY-SA 3.0 |
| [Catch2](https://github.com/catchorg/Catch2) | BSL-1.0 | Test framework (not distributed) |

A distributed binary must carry these licence texts alongside arraw's own.
