# Local adjustments are masked deltas summed into the chain

The [feature brief](../desired-features.md) asks for up to 16 masked
adjustments per photograph: **linear** (a graduated fade), **radial** (an oval
with feather and invert) and **brush** (a stencil painted on the photograph).
Each mask carries its own tone and colour deltas. The
[local adjustment plan](../ideas/local-adjustment-plan.md) chose how; its
Decisions table (user, 2026-10-08) is binding here. This ADR fixes what that
plan left to it: the model, the equations, the Temp/Tint law and its
constants, the shape maths, how Presence reads its context under masks, the
brush stroke contract, the GPU layout, the plan's grouping and taps,
persistence and the front ends.

It is written ahead of the code (step 0 of the plan). Statements about today's
code cite the file; everything else is what steps 1 to 6 build. The brush
parts were provisional until the brush prototype (plan step 4), which amended
sections 6, 7 and 9 (see the note of 2026-10-10 at the end).

## Decision

### 1. The model

**`DevelopState` gains the list beside the settings** (`include/LocalAdjustments.h`,
`include/DevelopState.h`). `DevelopState.h` already reserves the place: edits
that belong to one image are siblings of `settings`, as lists with stable ids
whose large payloads are shared.

```text
DevelopState
  settings                 DevelopSettings                 (unchanged)
  localAdjustments         std::vector<LocalAdjustment>    at most 16, in order
  nextLocalAdjustmentId    LocalAdjustmentId               the counter, persisted

LocalAdjustment
  id        LocalAdjustmentId   unique in the state
  name      std::string         empty: the front end shows "Linear 2" and the like
  enabled   bool
  opacity   float               0 to 1, scales every delta
  invert    bool
  shape     Mask                std::variant<LinearMask, RadialMask, BrushMask>
  deltas    LocalDeltas         one float per row of the local table (section 2)

LinearMask  from, to: CorrectedPoint          weight 1 at from, 0 at to
RadialMask  centre: CorrectedPoint; radiusX, radiusY (long-edge units);
            angle (degrees); feather (0 to 1)
BrushMask   strokes: std::shared_ptr<const StrokeList>   (section 6)
```

`CorrectedPoint` and `SensorPoint` are new public types: positions normalised
per axis to the frame (ADR 009), distinct from each other and from
`SourcePoint` and `UprightPoint` (`src/core/GeometryPlan.h`, which are in
source edge units). Without lens corrections both equal the source normalised
by its own size, and convert by named functions only.

**Ids.** `LocalAdjustmentId` wraps a `std::uint32_t`. The counter starts at 1.
Adding or duplicating a mask takes the counter's value and increments it, so a
duplicate gets a new id. Removing a mask never lowers the counter. Undo restores
the counter with the state, so an id freed by undo may be handed out again; no
reachable state then holds both. Reading a document sets the counter to the
larger of the stored counter and the largest id read plus one.

**Edit rules live in core**, beside `Edits.h` (`include/LocalAdjustmentEdits.h`):
add (linear, radial, brush), duplicate, remove, reorder, rename, enable,
invert, set opacity, set a delta, move a handle, append a stroke. Each takes a
state and returns a new one, as `withValue` does.
- Adding or duplicating when the list holds 16 throws `std::invalid_argument`
  and leaves the state unchanged. `canAddLocalAdjustment(state)` tells a front
  end whether to grey the action out.
- An id that is not in the list throws `std::invalid_argument`.

**Validation** (`validate(const DevelopState&)` and every edit rule):
- Every number must be finite; a non-finite one is refused.
- Out-of-range values are clamped, as for settings (ADR 008): opacity and
  feather to 0 to 1, deltas to their local range (section 2), positions to
  -2 to 3 per axis, radii and brush radii to at most 4 long-edge units, angle
  wrapped into [-180, 180).
- Degenerate geometry is refused: a linear mask whose endpoints are closer than
  `minimumMaskExtent` = 0.001, or a radial radius below it. A state knows no
  frame size, so the endpoints' distance is measured in normalised
  coordinates, `sqrt(du^2 + dv^2)`; in the isotropic metric of section 4 that
  is at least `0.001 * min(W, H) / L`, never zero. Radii are already in
  long-edge units.
- Duplicate ids, an id of zero, an id at or above `nextLocalAdjustmentId`, or
  more than 16 entries, are refused. (Reading repairs the counter first, as
  above, so only a state built in code can fail the counter check.)
- Handles may lie outside the image.

**Equality is semantic.** `BrushMask` compares equal when its pointers are
equal or, failing that, when the stroke lists' contents are. A state copied
and unchanged is never a spurious edit, and a reloaded one equals the saved one.

**View state stays out.** The selected mask, overlay visibility, the active
tool and a stroke being painted belong to the window.

**Tests.** A seventeenth add or duplicate throws and leaves the state equal;
an unknown id throws; a duplicate gets a new id; removing never lowers the
counter; each validation refusal and clamp above; a brush mask equal by
contents behind a different pointer.

**`shape` can later become a list of components with an operation** (add,
subtract, intersect) without changing anything around it: everything below
reads a mask's weight, never its shape.

### 2. The equations

**The local table** (`localAdjustmentDescriptors`, next to
`developSettingDescriptors` in `include/SettingDescriptors.h`): key, range,
default 0, the global control it acts on, and its position in the chain. It
drives JSON and XMP keys, Python names, slider rows and history wording. Its
order is the panel's (Lightroom's Basic order) and the GPU's array order:

| # | Key | Python | Local range | Global control (its range) | Chain position |
|---|---|---|---|---|---|
| 0 | `relativeTemperature` | `relative_temperature` | -100 to 100 | none | after `toWorking` |
| 1 | `relativeTint` | `relative_tint` | -100 to 100 | none | after `toWorking` |
| 2 | `exposure` | `exposure` | -4 to 4 EV | Exposure (-5 to 5) | exposure gain |
| 3 | `contrast` | `contrast` | -100 to 100 | Contrast (-100 to 100) | `shapeTone` |
| 4 | `highlights` | `highlights` | -100 to 100 | Highlights | `shapeTone` |
| 5 | `shadows` | `shadows` | -100 to 100 | Shadows | `shapeTone` |
| 6 | `whites` | `whites` | -100 to 100 | Whites | `shapeTone` |
| 7 | `blacks` | `blacks` | -100 to 100 | Blacks | `shapeTone` |
| 8 | `texture` | `texture` | -100 to 100 | Texture | `applyPresence` |
| 9 | `clarity` | `clarity` | -100 to 100 | Clarity | `applyPresence` |
| 10 | `dehaze` | `dehaze` | -100 to 100 | Dehaze | `applyPresence` |
| 11 | `saturation` | `saturation` | -100 to 100 | Saturation | `adjustColor` |
| 12 | `vibrance` | `vibrance` | -100 to 100 | Vibrance | `adjustColor` |

The global ranges are those of `include/ToneSettings.h`,
`include/ColorSettings.h` and `include/PresenceSettings.h`.

**The weight.** Mask `i` has a weight `w_i` in [0, 1] at every pixel
(sections 4 and 6), inverted to `1 - w_i` when `invert` is set. The plan
holds `k_i,c = opacity_i * delta_i,c`, worked out once on the host in float.

**The sum, then one clamp, then the global resolution.** For every control
`c` of the table and every pixel:

```text
s_c = 0;  for i in list order: s_c += w_i * k_i,c          (float)
if s_c == 0:  the pixel uses the plan's global value for c, as resolved today
else:         e_c = clamp(g_c + s_c, low_c, high_c)
              then e_c is resolved by the same expression the global setting uses
```

`g_c` is the global setting in setting units, already clamped (zero for
Temp and Tint), and the clamp is the global control's range (the local range
for Temp and Tint, which have no global counterpart). Summing first and adding
the global value last makes two masks that cancel exactly cancel to the
global value. Clamping once, to the global range, keeps ADR 013's
monotonicity argument: every pixel's tone scale is one the global sliders
could produce.

**Resolution per control** (each is the expression in today's code, read per
pixel instead of once):

| Control | Per pixel, when `s_c != 0` | Today's expression |
|---|---|---|
| Exposure | `gain = exp2(e)` | `tonePlanFor`, `src/core/ToneSettings.cpp` |
| Contrast | `slope = exp2(e / 200)`, `scale = pow(greyPivot, 1 - slope)` | `contrastSlopeFor` |
| Highlights, Shadows | `0.12 * e / 100` | `toneShiftFor` with `regionalReach` |
| Whites, Blacks | `0.08 * e / 100` | `toneShiftFor` with `endpointReach` |
| Texture, Clarity, Dehaze | `e / 100` | `presencePlanFor`, `src/core/Presence.cpp` |
| Saturation, Vibrance | `e / 100`, applied when `e != 0` | `colorAdjustmentPlanFor`, `src/core/ColorAdjustments.cpp` |
| Temp, Tint | the log-gain law (section 3) | none |

**What becomes per-pixel.** These plan fields gain a per-pixel value where a
pixel's local sum is non-zero: `exposureGain`, `contrastSlope`,
`contrastScale`, `shadowShift`, `highlightShift`, `blackShift`, `whiteShift`
(`src/core/ProcessingPlan.h`), `PresencePlan::texture`, `clarity` and `dehaze`
(`src/core/Presence.h`), `ColorAdjustmentPlan::saturation`, `vibrance` and
their `adjusts…` flags (`src/core/ColorAdjustments.h`), and the new
Temp/Tint gain. `shapesTone` becomes per-pixel too: a pixel shapes tone when
the plan does or any of its five tone sums is non-zero.

**What stays global.** The shoulder (`shoulderKnee`), the tone curves, HSL,
Black & White, Colour Grading, `toWorking`, noise reduction, geometry and
effects. A Presence term whose effective amount is zero contributes nothing,
as a global one at zero does today.

**Flags.** The plan's local block holds `touched`, one bit per control that
any mask in the block carries, so the per-pixel loop sums only those; a
control no mask touches costs nothing. Contrast is the expensive one (an
`exp2` and a `pow` a pixel): only `touched.contrast` makes the chain resolve
it per pixel.

**Neutral cases are bit-identical.**
- No masks, every mask disabled, every mask at opacity 0, or every delta zero:
  the local block is empty (disabled masks, and masks whose every `k` is zero,
  are left out of the plan), the chain takes exactly today's path, and the output is today's bit
  for bit on each backend.
- With masks present, a pixel where every local sum is exactly zero takes the
  plan's global values, so it is bit-identical to the render without masks on
  the same backend. This holds outside every mask's coverage and where masks
  cancel exactly (equal weights and opposite `k`).

**Tests.** Each of the eleven non-Temp/Tint controls: a full-weight mask of
`k` on a global `g` equals the global render at `g + k` (to float tolerance),
including past the clamp; the neutral cases above, bit for bit; two masks
cancelling; sixteen overlapping masks against the same sum written as one.

### 3. Relative Temp and Tint

**A diagonal gain in the working space, right after `toWorking`**, where white
balance lives, and before exposure. With `T` and `N` the clamped sums of
`relativeTemperature` and `relativeTint`:

```text
log2 g_R = 0.16 * T/100 + 0.19 * N/100
log2 g_G = 0
log2 g_B = -0.43 * T/100 + 0.31 * N/100
g <- g / (0.2627 g_R + 0.6780 g_G + 0.0593 g_B)
colour <- g * colour            (per channel)
```

Positive Temp warms, as raising the global temperature does; positive Tint
moves toward magenta, as the global Tint does (`include/WhiteBalance.h`: a
positive tint "shifts the photograph toward magenta"). Because the gains are
exponentials of linear functions of `T` and `N`, summing in setting units
is summing log gains (up to the normalisation, one scalar applied after the
sum): two masks of Temp 50 overlapping fully equal one of Temp 100. When `T` and `N` are both exactly zero no gain is applied, which
keeps the neutral case bit-identical whether or not `Y(1, 1, 1)` rounds to exactly 1 in float.

**Normalised by the working-space luminance row** (`colorspaces::workingLuminance`,
Rec.2020's 0.2627, 0.6780, 0.0593, `src/core/ColorSpaces.h`). The gain acts on
working-space colours, and every later stage that reads brightness
(`shapeTone`, `applyToneCurves`, `rollHighlights`, `applyPresence`) measures it
with that row. So a neutral keeps exactly the luminance every later stage sees,
and a local Temp never brightens or darkens greys. The as-shot row
(`asShotLuminanceRow`, ADR 039) maps *source* channels before `toWorking`, so it
belongs to a different space; it would make the normalisation camera-dependent
and different for a RAW and a JPEG. The Presence detail is still measured on
the source colour before both white balances (`developToCurveInput`), so a
local Temp, like the global one, never changes what Texture, Clarity or Dehaze
see.

**How the constants were obtained.** A throwaway program (not in the
repository) linked `libarraw` and called `whiteBalanceGains`
(`src/core/WhiteBalance.cpp`) at 5500 K / tint 0 and at 7000 K, 4000 K,
tint +40 and tint -40. For each it took the change of gains `d = G(L1) / G(L0)`
in camera space, mapped a neutral through it into the working space
(`toWorking * diag(d) * toWorking^-1 * (1, 1, 1)`, which is how a grey
lit by 5500 K renders under the new setting), normalised by the luminance
row, and read the log2 ratios of red and blue to green. A ±1500 K step around
5500 K is -68 / +39 mired, so the two directions differ; the constants are their
mean (+T from 7000 K, the negated 4000 K step; +N from tint +40, the negated
-40 step):

| Camera | Temp: R/G, B/G (log2) | Tint: R/G, B/G (log2) |
|---|---|---|
| Working space (a camera whose primaries are Rec.2020, unit calibration) | +0.164, -0.431 | +0.189, +0.306 |
| Sony ILCE-7M3 (LibRaw's Adobe matrix, rows normalised as LibRaw does) | +0.168, -0.446 | +0.192, +0.309 |
| Canon EOS 5D Mark IV (the same) | +0.144, -0.436 | +0.198, +0.306 |

The working-space row was recomputed independently against the same library
and agrees to the third decimal. The two camera matrices were transcribed
from memory, not checked against LibRaw's table (there is none in the
container); they are a plausibility check, and the constants do not depend
on them.

The law applies in the working space for every photograph, so the constants
come from the working-space camera, rounded to two decimals; real cameras land
within 0.03 stops of them. For a real camera the global change is not exactly
diagonal in the working space (off-diagonal mass 3 to 8% of the diagonal), so
"matches" means the neutral axis. The resulting gains, after normalisation:

| `T`, `N` | g_R | g_G | g_B | The global setting it stands for (measured) |
|---|---|---|---|---|
| +100, 0 | 1.100 | 0.985 | 0.731 | 7000 K: 1.070, 0.991, 0.799 |
| -100, 0 | 0.901 | 1.007 | 1.357 | 4000 K: 0.868, 1.009, 1.478 |
| 0, +100 | 1.085 | 0.951 | 1.179 | tint +40: 1.083, 0.952, 1.184 |
| 0, -100 | 0.917 | 1.046 | 0.844 | tint -40: 0.916, 1.046, 0.851 |

**Same law for RAW and non-RAW.** The working space is shared, so a JPEG gets
a local Temp although its global temperature is refused today
(`colorMatrixFor`, `src/core/ColorSettings.cpp`).

**Under Black & White it acts as a colour filter before the mixer.** The gain
changes a coloured pixel's hue, saturation and luminance before
`applyBlackAndWhite` makes it grey, so a warm local Temp lightens reds and
darkens blues in the grey. Neutrals keep their grey with a zero mix. This is
documented, not suppressed. Local Saturation and Vibrance, like the global
ones, do nothing under Black & White (`adjustColor`).

**Test.** ±100 on a neutral equals the table above to 1e-3; `T` and `N` of
zero leave every pixel bit-identical; Temp 50 + Temp 50 on full weight equals
Temp 100; a neutral's working luminance is unchanged to 1e-6.

### 4. Linear and radial shapes

**The isotropic metric.** A normalised point `(u, v)` of the corrected frame
of size `W x H` is measured as `P = (u * W / L, v * H / L)` with `L = max(W, H)`:
long-edge units (ADR 009), so a circle is a circle on screen and the bands of
a linear mask are perpendicular to its line. `W`, `H` are the size of the
source being rendered (a pyramid level, a half-size decode, or the full
source), as the geometry's normalised crop is (ADR 023).

**Linear.** With `A`, `B` the endpoints `from` and `to` in this metric and
`D = B - A`:

```text
t = dot(P - A, D) / dot(D, D)
w = 1 - smoothstep(0, 1, t)          (smoothstep as in ProcessingPlan.h)
```

One at `from`, zero at `to`, a smooth fade between, constant along lines
perpendicular to `from -> to`.

**Radial.** With centre `C`, radii `rx`, `ry` and angle `theta` (degrees,
turning the x radius from the frame's +x towards +y, which is clockwise on
screen before orientation; a mirrored orientation shows it the other way):

```text
q = R(-theta) (P - C);   d = sqrt((q.x / rx)^2 + (q.y / ry)^2)
inner = 1 - max(feather, p / min(rx, ry))
w = 1 - smoothstep(inner, 1, d)
```

`p` is one pixel of the rendered source in long-edge units (`1 / L`). One
inside `inner`, zero at and beyond the boundary. Feather 0 gives a hard edge
antialiased over one pixel along the short axis; any feather narrower than a
pixel renders the same at that level.

**Invert.** `w <- 1 - w`, for every kind. An inverted brush with no strokes
covers the whole frame.

**Resolved into source-pixel coefficients.** The plan never holds normalised
points. For the rendered source's size it holds, per mask, the coefficients
that take a pixel centre `(x + 0.5, y + 0.5)` in source pixels straight to
the shape's variable, composed in double and stored as float:
- linear: `t = alpha * (x + 0.5) + beta * (y + 0.5) + gamma`;
- radial: the centre `(cx, cy)` in source pixels, a 2x2 matrix `M` with
  `q' = M (x + 0.5 - cx, y + 0.5 - cy)` and `d = |q'|`, and `inner`.

A reduced preview and a full export therefore evaluate the same field at
their own pixels, and the GPU evaluates exactly what the CPU does. Pixel scale
does not enter the shapes: positions and radii are fractions of the frame.

**Region renders evaluate the same field.** The pointwise pass covers the
whole source and the region is cut after geometry (ADR 025), so a region with
masks is the crop of the whole render bit for bit. When the earlier stages are
later restricted to a region's footprint, linear and radial masks need no
margin, provided the coefficients keep taking whole-source pixel coordinates;
brush coverage must be cut at the same footprint.

**Tests.** Anchoring under crop, straighten, every orientation and flip;
preview against export; odd and non-square sizes; a region against the whole
render; feather 0 against narrow feathers; invert; masks outside the frame.

### 5. Texture, Clarity and Dehaze under masks

**The context's bases follow the reachable amounts, not the amounts.** For each
of Texture, Clarity and Dehaze the plan takes the interval every pixel's
effective amount lies in:

```text
low_c  = clamp(g_c + sum over the plan's masks of min(0, k_i,c))
high_c = clamp(g_c + sum over the plan's masks of max(0, k_i,c))
```

Weights lie in [0, 1], inverted or not, and opacity is already folded into
`k`, so `s_c` lies in the two sums' interval at every pixel; the clamp is
monotone, so every pixel's effective amount lies in `[low_c, high_c]`. It is
conservative: an empty brush, or a mask wholly outside the frame, still
counts. Disabled masks and masks whose `k` is zero are not in the plan
(section 2), so they never prepare a base.
- The fine base (Texture) exists when Texture's interval is not `[0, 0]`.
- The coarse base (Clarity) exists when Clarity's interval is not `[0, 0]`.
- Dehaze's floor exists when `high > 0`: the opening, reconstruction and
  floor blur of ADR 041.
- Dehaze's mean exists when `low < 0`: the broad blur of ADR 041.
- The coarse cells unblurred exist when Clarity's base or the floor does.

Both haze bases share one reduction of the coarse cells. `PresencePlan`'s one
`haze` base (`src/core/Presence.h`) becomes two, `hazeFloor` and `hazeMean`,
and `presenceContextFieldsOf` lists both. A plan with only a global Dehaze has
exactly the one its sign needs, with today's parameters, so its pixels do not
change. Cost on the GPU: thirteen renders for the floor and three for the mean
today; both share the reduction, so fifteen.

**Each pixel selects by the sign of its effective Dehaze.** Positive reads the
floor against the coarse cells; negative reads the mean; exactly zero reads
neither and changes nothing (no veil, no chroma). `PixelContext` gains
`hazeMean` beside the floor. Texture and Clarity read their bases only where
their effective amount is not zero.

**A base that does not exist is never read.** In exact arithmetic the interval
rule makes this automatic. In float the per-pixel sum and the host's bound
may round differently (and a shader compiler may contract or reorder), so at
an interval end that is exactly zero a pixel could come out a rounding error
past zero. The rule is therefore stated per pixel as well: a control whose
base for that sign is absent contributes nothing at that pixel. Every
Presence term is proportional to its amount, so the two readings differ by a
rounding error. The block carries which bases exist (the local header's
flags, section 7), and the CPU tests the plan's bases, not the amount's sign
alone.

**The context is still rebuilt with every pointwise run**, from the pixels at
the Denoise boundary (ADR 041; `runPointwise` in `src/core/Develop.cpp`,
`runPasses` in `src/gpu/GpuDevelop.cpp`). It depends on the bases that exist,
never on mask geometry, and on amounts only through which bases exist. Caching it apart from the pointwise run,
keyed by the Denoise prefix and `presenceContextFieldsOf`, remains an optional
performance step.

**Tests.** Mixed signs across one frame against two single-sign renders
composed by hand; masks that cancel to zero read neither base; local-only
Presence with global zero; global positive Dehaze with a negative mask; an
interval end exactly at zero (global Dehaze -50, one mask +50 at full weight:
no floor is prepared and none is read); the bases a plan prepares for given
globals and `k`, as a table test of the interval rule with opacity and invert;
both backends.

### 6. Brush: the stroke contract

```text
StrokeList   rasteriser: std::uint32_t;
             strokes: std::vector<std::shared_ptr<const Stroke>>; a content hash
Stroke       radius (long-edge units, 0.0005 to 1), hardness (0 to 1),
             flow (0 to 1), erase (bool), points: std::vector<SensorPoint>
             (1 to 10 000)
```

Strokes, not rasters, are stored, in the sensor frame (ADR 009). Pressure is
reserved and ignored. A list is persistent: appending makes a new list that
shares every earlier stroke and extends the content hash.

**Dabs by distance.** Arc length is measured in the long-edge metric of the
raster being made: a point `(u, v)` sits at `(u * W / L, v * H / L)`, with
`W x H` the raster and `L = max(W, H)`. A dab is placed at every arc length
`k * s` from the first point, with `s = 0.25 * radius` and `k = 0, 1, …`,
computed from the integer `k`, never by accumulation. One more dab is placed
at the last point when `(k_last) * s` falls short of the length. A single
point, or a run of equal points, is one dab. Placement is in double precision.

The dabs do not depend on the pointer's event rate. An extra point on a straight
segment gives the same coverage bit for bit when the split is exact in
floating point, and within 1e-5 otherwise. Extending a stroke keeps every
`k * s` dab and moves only the end dab.

**Dab profile.** In raster pixels, with `R = radius * L`, a dab is drawn with
radius `R_d = max(R, 1.5)` and flow `f_d = flow * (R / R_d)^2`. A thin stroke
therefore keeps its weight: it neither falls between pixel centres nor changes
with its sub-pixel position. With `inner = min(hardness * R_d, R_d - 1)`, at a
distance `r` from the dab's centre:

```text
d = 1 - smoothstep(inner, R_d, r)          (0 for r >= R_d)
paint:  m <- m + f_d * d * (1 - m)
erase:  m <- m * (1 - f_d * d)
```

Coverage `m` starts at 0. Strokes apply in list order, and dabs in path order.
Pixel `(i, j)` is evaluated at its centre `(i + 0.5, j + 0.5)`. The pixel loop
uses only `+ - * /`, `sqrt` and comparisons, and is built without
floating-point contraction. A pixel's bits therefore do not depend on the
banding, the tiling or the platform. Two golden digests pin version 1.
Radius, hardness, flow and erase are captured per stroke when it begins.

**Rasteriser version.** `StrokeList::rasteriser` is 1 for the rules above. An
arraw keeps rendering every version it has written. A version it does not
know drops the mask with a warning (section 9).

**Caps.** Per stroke, 1 to 10 000 points. Per mask, at most 2 000 strokes and
100 000 points in all. Two budgets bound the work without knowing a raster
size, with lengths measured in normalised `(u, v)` units, which bound the
long-edge metric for every aspect:
- swept area, `Σ length * radius <= 4`;
- dabs, `Σ length / (0.25 * radius) <= 2 000 000`.

The edit rules refuse an append past any cap or budget with
`std::invalid_argument`, and leave the list unchanged.

**Rasterising and caching.** `rasteriseBrush(strokes, size)` is a pure
function and the reference. There is no pixel scale: radii are in long-edge
units, so the size alone fixes the pixels. A cache in front of it is an
optimisation that correctness never relies on:
- it is keyed by the stroke list (pointer, then content hash and contents),
  the raster size and the rasteriser version;
- it holds float coverage in 128-pixel tiles. An appended stroke is painted
  onto clones of the tiles its dabs touch, on top of the longest held prefix.
  Untouched tiles are shared between entries;
- it is bounded by an LRU budget of 512 MiB of distinct tiles, and it serves
  the sizes the window renders. Export rasterises outside it, band by band.

Cached and uncached coverage are equal bit for bit.

**During a gesture** the window keeps two tile states. The first holds the
prefix plus the live stroke's settled dabs (those at `k * s`). The second is
that plus the end dab. A pointer update paints only the new settled dabs onto
clones of the first state, then the end dab onto a clone of that. This equals
the reference bit for bit, because the end dab is painted last. Commit freezes
the stroke into a new `StrokeList` that shares the previous strokes. Undo
restores the previous list, whose tiles the cache still holds. Cancel drops
the live stroke.

**Resolution.** Coverage is rasterised at the rendered source's size, one
coverage pixel per source pixel. A preview's coverage is therefore at the
preview's size. One level coarser was measured and rejected: at hardness 1 it
puts 2.7 to 2.8 times as many pixels more than 32/255 off, and edges grow from
1.6 to between 2.2 and 3.4 px.

**Tests.**
- The same path sampled at different event rates gives identical coverage
  when the split is exact, and within 1e-5 otherwise.
- The same strokes at two raster sizes agree after box-halving: max 0.02 and
  mean 0.00015, or a mean of 0.005 at hardness 1.
- A thinnest stroke has a stable weight across sizes and sub-pixel phases.
- Dab placement matches an independent placement from this text.
- A reloaded stroke list rasterises bit-identically.
- A cached and an uncached raster are equal, for any tile size and thread
  count.
- An extended stroke differs from the original only within `R_d + s` of the
  old end point and within `R_d` of the added path.
- Rasteriser 1's golden digests hold.

### 7. GPU

**The local block extends the pointwise uniform block.** `GpuContext` binds one
uniform buffer per pass, at binding 1 (`bindingsFor`,
`src/gpu/GpuContext.cpp`), so a second block would change every pass's layout.
`GpuPointwiseBlock` (`src/gpu/GpuPlan.h`, 384 bytes today) grows at its end,
std140, with `offsetof` `static_assert`s and the shader-layout reflection test
(`tests/gpu/test_GpuShaderLayout.cpp`):

```text
offset 384   uvec4 localHeader     count, touched bits, flags (which Presence
                                   bases exist, section 5), padding
offset 400   vec4  localGlobal[4]  g_c in setting units, table order (13 used)
offset 464   GpuLocalMask local[16], 112 bytes each:
               uvec4 kind, invert, coverage texture, coverage channel
               vec4  shapeA        linear: alpha, beta, gamma, 0
                                   radial: cx, cy, inner, 0
               vec4  shapeB        radial: M row-major; linear: 0
               vec4  k[4]          opacity * delta, table order (13 used)
size 2256
```

It is a fixed size and always uploaded (2 KB a render). Under the 16 KB
uniform block every target backend guarantees.

**Bindings.** 0 source, 1 the block, 2 tone curves, 3 fine base, 4 coarse
base, 5 coarse cells (as today), 6 haze floor, 7 haze mean (new; the image
stands in when off, as for every grid), 8 to 11 brush coverage. Twelve
bindings, eleven of them textures: within the 16 sampled textures per stage
that Vulkan and OpenGL ES 3.0 guarantee; D3D11 and Metal allow more.

**Brush coverage packing.** Four brush masks go in each RGBA8 texture, in up
to four textures (bindings 8 to 11). Every QRhi backend supports RGBA8, so this
needs no format check. The CPU rasterises float coverage and quantises it to 8
bits with a 4x4 ordered (Bayer) dither. The dither is anchored to the raster
pixel and offset per mask, so that masks do not dither in step. Both backends
read the same texels (`texelFetch` at the pixel, as the source), so coverage
adds nothing to the parity gap.

Measured at +4 EV over a soft, low-flow stroke, plain rounding left contours of
0.28 to 0.40 ΔL* between plateaus 156 to 174 px wide. The dither leaves no
contour, and a blurred error of 0.02 ΔL*. A brush mask's `coverage texture` and
`channel` say where it lives. Sixteen full-size brush masks take 366 MiB at
24 MP. RGBA16F, at twice the memory, is the fallback if the dither is ever
unwanted.

**Parity.** One shader function per shape and per resolution of section 2,
mirroring the C++ of the same name line for line. Held to the pointwise
tolerance, 3e-5 relative (ADR 041). Cases: each control alone and all
together, narrow feathers, overlaps, cancellation, 16 masks, inverted masks,
odd sizes and pixel scales 1 to 8, mixed-sign Dehaze, a camera-native fixture.

### 8. Plan, checkpoints and taps

**The local block joins the Pointwise group.** `ProcessingPlan` gains
`LocalPlan local`: the resolved masks (kind, invert, coefficients, coverage
slot, `k`), the globals in setting units, `touched`, and each brush mask's
`std::shared_ptr<const StrokeList>` and raster size, compared as in section 1.
`stagesOf` (`src/core/ProcessingPlan.h`) lists it in the pointwise tie. A mask
edit therefore invalidates Pointwise onwards and never Denoise: it resumes
from the Denoise checkpoint, as a tone edit does (ADR 024). Presence base
changes caused by local amounts sit in `presence`, which is already in that
group.

`planFor(encoding, state, pixelScale)`, which knows no size, leaves the local
block empty, as it leaves Presence off. The buffer and `Photo` overloads
resolve it.

**The curve-input tap reads the local controls before it.** The chain order
(`developToCurveInput` and `developPixel` in `ProcessingPlan.h`, `main` in
`src/gpu/shaders/develop.frag`):

```text
toWorking -> local Temp/Tint -> exposure -> shapeTone -> applyPresence
  -> [curve input tap] -> tone curves -> shoulder -> adjustColor
```

So eleven local controls act before the tap: `relativeTemperature`,
`relativeTint`, `exposure`, `contrast`, `highlights`, `shadows`, `whites`,
`blacks`, `texture`, `clarity`, `dehaze`. Two act after it: `saturation`,
`vibrance`. (Dehaze's own chroma is part of Dehaze, before the tap.)

`curveInputFieldsOf` gains `preTapLocalFieldsOf(plan.local)`: the masks that
carry a non-zero `k` for one of the eleven, each with its kind, invert,
coefficients, coverage identity and those eleven `k`; and the eleven globals.
A Saturation or Vibrance mask edit, or moving a mask that only carries them,
leaves `sameAtTap` true and the curve histogram alone. Local Temp/Tint sits
before the GPU's `AfterMatrix` probe, so that probe still means "after white
balance"; its description in `src/gpu/GpuPlan.h` ("after the source-to-working
transform") changes to say so, and its CPU reference applies the local gain
too.

**Tests.** A Saturation-only or Vibrance-only mask edit, and moving a mask
that carries only those, leave `sameAtTap` true; any edit to one of the eleven
pre-tap controls, to a pre-tap mask's geometry or invert, or a reorder of
pre-tap masks makes it false; a mask edit resumes from the Denoise checkpoint
and never reruns noise reduction; a plan built twice from equal states
compares equal, brush masks included.

### 9. Persistence

**State JSON.** `stateToJson(const DevelopState&)` and
`applyStateJson(std::string_view, DevelopState base, DiagnosticLog&)` sit
beside `settingsToJson` and `applySettingsJson` (`include/SettingsJson.h`),
which stay settings-only. The document is the settings document plus one key:

```json
{"arraw": 1, "settings": {…},
 "localAdjustments": {"version": 1, "nextId": 4, "masks": [
   {"id": 3, "type": "radial", "name": "", "enabled": true, "opacity": 1,
    "invert": false,
    "geometry": {"centre": [0.5, 0.4], "radius": [0.2, 0.1], "angle": 30,
                 "feather": 0.5},
    "deltas": {"exposure": 0.5, "dehaze": 20}}]}}
```

A linear mask's geometry is `{"from": [x, y], "to": [x, y]}`; a brush's is
`{"rasteriser": 1, "strokes": [{"radius", "hardness", "flow", "erase",
"points": [[x, y], …]}]}`, the numbers in shortest decimal as everywhere in
the document (only XMP stores strokes as base64, below), within the caps of
section 6. Only non-zero deltas are written; an absent one is 0. When
`localAdjustments` is present it replaces the base's list and counter whole;
absent, the base's list stays. `stateToJson` therefore
always writes the key, an empty `masks` included, so a written state applied
onto any base gives that state back.

**XMP.** In the arraw namespace, next to the settings, in lower camel case as
every arraw key is:
- `arraw:localAdjustments`, an `rdf:Seq` of `rdf:li rdf:parseType="Resource"`
  structures holding `arraw:id`, `type` (`linear`, `radial`, `brush`), `name`,
  `enabled`, `opacity`, `invert`, the geometry (`fromX`, `fromY`, `toX`,
  `toY`; `centreX`, `centreY`, `radiusX`, `radiusY`, `angle`, `feather`; or
  `rasteriser` and `strokes`), and the non-zero deltas by their table key;
- `arraw:localAdjustmentsVersion`, the list format, 1;
- `arraw:nextLocalAdjustmentId`, the counter.

A write sets all three whenever the list is non-empty or the counter is above
1, and otherwise removes any that are present, so a state with no masks and a
fresh counter leaves no trace and every written state reads back equal.
Numbers are written in shortest decimal (`include/ShortestDecimal.h`), as the
settings are, so they round-trip exactly.

Brush strokes: `arraw:strokes` is an `rdf:Seq` with one base64 string per
stroke (RFC 4648 alphabet, padded, no line breaks). The bytes are:
- the format, 1;
- flags (bit 0 erase, the others 0);
- radius, hardness and flow as little-endian float32 bits;
- the point count as a LEB128 varint;
- for each point, `u` then `v`, each as the zigzag LEB128 difference of the
  float's order-preserving bit pattern from the previous point's (from 0.0 for
  the first point).

The form is canonical: shortest varints, zero padding bits, and nothing after
the padding. It round-trips exactly. It takes about 7.6 bytes per point, where
shortest-decimal text took 21.3. The caps are those of section 6, and the edit
rules hold them, so a saved list always reads back equal. On reading, points
past 10 000 are cut from their stroke and strokes past 2 000 are dropped. From
the first stroke that would pass the mask's point, area or dab budget, that
stroke and every later one are dropped. Each of these gives a warning.

**Reading.**
- A document without the list loads with no masks.
- Each structure is read in any of RDF's equivalent spellings
  (`rdf:parseType="Resource"`, a nested `rdf:Description`, fields as
  attributes), since other XMP tools may rewrite one as another. Only
  top-level properties of a description are settings (`descriptionsOf`,
  `occurrencesOf` in `src/core/Sidecar.cpp`), so a mask's `arraw:exposure`
  is never read as the global one.
- Dropped with a warning naming the entry (position, id, type and reason):
  an unknown type, a malformed entry, a non-finite number, degenerate
  geometry, an unknown rasteriser version, a duplicate id (the later one) and
  every entry past 16.
- An unknown delta key is dropped from its mask with a warning; the mask stays.
- An out-of-range number is clamped with a warning.
- No unknown mask or field is retained: arraw owns the list and rewrites it
  whole on every write (the Decisions table).
- A list whose version is newer than this arraw's is read as far as it is
  understood, with a warning, and the sidecar is then **not written back**, as
  a newer `arraw:version` already is not (`writeSidecarFor`,
  `src/core/Sidecar.cpp`). Otherwise saving would destroy what a newer arraw
  wrote.
- `readUnknownKeys` skips the three new properties. An arraw from before this
  ADR reports them as unknown settings, renders without masks, and leaves them
  in place when it writes (it sets only the properties it knows).
- Foreign XMP is preserved as today. `sidecarVersion` stays 1: the meaning of
  the settings does not change.
- A sidecar holding the list records a state (`SidecarContents::state`), as one
  holding any settings key does (ADR 039).

**Never copied.** Masks belong to one photograph. No copy section carries them,
and `withLook` (`src/core/Edits.cpp`), which edits `state.settings` through the
descriptor table, leaves the target's list and counter alone. Presets, when
they arrive, are built on `Look` and inherit this.

**Tests.** JSON and XMP round trips of every kind, disabled and inverted
masks, names, opacity, the counter and an empty list with a raised counter,
each reading back equal; every drop and clamp above with its warning; the
counter repair; a newer list version blocking the write and leaving the file
byte-identical; a sidecar written here read by a build without the list
(unknown-key warnings, masks kept on its write; a fixture stands in for the
older build); the alternative RDF spellings; a paste and a look applied onto
a state with masks leave its list and counter alone.

### 10. Front ends

**Command line.** No flags create or change masks; `--exposure` and the like
stay global. `export` renders the masks a sidecar holds. `info` lists each mask
(type, name or default name, enabled, invert, opacity, non-zero deltas), and
`--json` adds the geometry, as `stateToJson` writes it.

**Python.** `DevelopState.local_adjustments` (a tuple of frozen
`LocalAdjustment`, ids included) and the shortcut `photo.local_adjustments`;
`add_linear_mask(from_, to, **deltas)`, `add_radial_mask(centre, radius_x,
radius_y, angle=0, feather=0.5, **deltas)`, `add_brush_mask(strokes,
**deltas)`, each also taking `name`, `opacity`, `invert`, `enabled`, and
appending, so the new mask is `local_adjustments[-1]`; `with_local_adjustment(id,
**changes)`; `without_local_adjustment(id)`. All return new photos; deltas use
the table's Python names. The `.pyi` is regenerated. CPU use needs no
graphics initialisation. A CLI/Python parity test renders one sidecar with
masks through both.

**GUI** (plan section 9, summarised):
- a Masks panel in the develop dock (add, rename, enable, invert, duplicate,
  delete; the selected mask's opacity and delta rows through
  `SettingPresentation`);
- a mask tool, a controller like `CropModeController`, with linear and radial
  handles drawn through view, composition, upright and source;
- a red overlay of the selected mask's coverage (O toggles), from the same
  weight functions as development;
- the brush tool (size, hardness, flow, erase on Alt, `[` and `]`, a cursor
  showing radius and hardness).

Gestures follow ADR 022:
- one handle drag, slider drag or stroke is one begin, update, commit;
- entering crop mode, switching tool or photograph, or losing pointer capture
  cancels a gesture in progress;
- mask and crop modes are exclusive; pan stays on Space.

**History.** Mask edits commit with origin `Edit`. `describeChange` gains a
local part (mask ids added, removed or reordered; per changed mask, its
geometry, strokes, flags or the table keys whose deltas differ). The front end
words "Mask added" or "Linear 2: Exposure +0.50" from it, as ADR 022's
amendment requires, rather than from new origins.

## Consequences

- A mask edit pays the Presence context (when Presence is reachable) and the
  chain, from the Denoise checkpoint; never noise reduction.
- The chain grows by up to 16 weight evaluations and 13 short sums a pixel,
  and, where a mask carries them, an `exp2` for exposure, an `exp2` and a `pow`
  for contrast, and two `exp2` for Temp/Tint. Its cost with 16 masks is
  measured in step 2 on the CPU and in step 3 for slider response; nothing is
  promised before.
- `PresencePlan`, `PixelContext`, `presenceContextFieldsOf` and the GPU's
  Presence inputs change shape (two haze bases). Plans with only global
  Presence keep their pixels.
- `GpuPointwiseBlock` grows from 384 to 2256 bytes, and the pointwise pass
  from six inputs to eleven.
- An empty brush mask with a Dehaze delta still prepares its base: the
  reachability rule is conservative.
- The counter is part of the state: adding a mask and removing it again
  leaves a state that differs from the one before (a real history step), and
  its sidecar carries the counter.
- Local Temp/Tint gives JPEGs a white balance control that the global one
  still refuses them.
- Older arraw builds warn about the new properties, render without masks and
  keep the list when saving; a newer list blocks writing in this one.
- Brush memory is real: coverage is at the rendered source's size, 91.6 MiB of
  float per mask at 24 MP (366 MiB for 16 as RGBA8 textures).
- The plan step 4 prototype amended sections 6, 7 (packing) and 9 (stroke
  encoding and caps) on 2026-10-10.

## Alternatives considered

- **Sequential per-mask chains** (each mask runs its own tone and colour stages
  on the result of the previous). Order-dependent, 16 times the chain for 16
  masks, and an exposure under a contrast under another exposure no longer has
  ADR 013's monotonicity argument. Summing in setting units is commutative,
  clamps once and costs one chain.
- **A weight context pass** (rasterise every mask's weight into a side image
  the chain reads, as Presence's context). Simple shaders, but 16 weights a
  pixel is 64 bytes at float, a pass of its own, and a parametric shape
  quantised to a raster. Linear and radial masks are a few multiplies
  analytically and exact at every level; only brushes need textures.
- **Raster brush storage** (store the painted coverage). Resolution-bound,
  megabytes per mask in a sidecar, and a preview-resolution stroke would be
  blurry in an export. Strokes are small, re-rasterise at any level, and
  ADR 009's frame rule applies to their points.
- **Opaque retention of unknown masks** (keep XML a newer arraw wrote and write
  it back). It cannot render them, ids and order would mix with masks it does
  own, and the user chose drop with a warning (Decisions table). Refusing to
  write a newer list covers the dangerous case.
- **One-sign Dehaze** (one haze base chosen by the global sign, or refusing
  masks whose sign differs). A negative amount in the floor's formula,
  `1 - dehaze * 0.6 * s * open`, scales the colour up rather than adding a veil, and refusing a negative Dehaze mask
  under a positive global would be a trap. Two bases, only when both signs are
  reachable, cost two extra renders.
- **The plan's symmetric two-constant Temp/Tint law**
  (`log2 g = (+aT - bN/2, bN, -aT - bN/2)`). Its best fit is `a = 0.30`,
  `b = 0.165` (with the Tint sign reversed: as written, positive Tint would
  have gone green, opposite to the global Tint). But a kelvin step moves blue
  2.6 times as far as red against green, and the symmetric law misses that by
  0.13 stops a channel at ±100: warming would read orange-red rather than
  yellow. The two-vector law costs the same.
- **A second uniform block.** It would keep `GpuPointwiseBlock` as it is, but
  `GpuContext` binds one block per pass at binding 1, so every pass would
  change for one.
- **New `EditOrigin` values for mask edits.** ADR 022 words steps from the
  states; a description of the local change keeps that rule.

## Note, 2026-10-08 (where the pieces went)

The restructuring this ADR builds on is done for the plan and the chain
(`docs/ideas/pipeline-restructuring-plan.md`, sub-step A). The local block of
this ADR is `PointwisePlan::local`, to be added to `PointwisePlan`
(`src/core/PointwisePlan.h`). The chain (`developToCurveInput`, `developPixel`,
`developToTap`, `curveInputFieldsOf`) lives in `PointwisePlan.h`, and it already
takes its per-pixel values as one `PixelAmounts` (`globalAmountsOf(plan)` for
now), so this ADR only replaces that value. `smoothstep` is in `TonePlan.h`
beside the tone weights, and the per-pixel resolution functions
(`exposureGainFor`, `contrastSlopeFor`, `contrastScaleFor`, `regionalShiftFor`,
`endpointShiftFor`, `resolveTone`) are there too, `noexcept` and taking clamped
inputs; `presenceAmountFor` is in `Presence.h` and `chromaAmountsFor` in
`ColorAdjustments.h`. Their GLSL mirrors are not
written yet. `ToneSettings.cpp` is now `TonePlan.cpp`.

For step 2: the CPU gates Clarity and Dehaze on whether their bases exist
(`Presence.cpp`, `plan.coarse.active()`, `plan.haze.active()`), the shader on the
amounts (`develop.frag`, `amounts.clarity`, `amounts.dehaze`). That was so
before step 1. Once amounts are per pixel, a pixel with a local Clarity under a
global Clarity of zero would branch differently on the two backends, so step 2
changes both gates together.

## Note, 2026-10-09 (what step 2 settled differently from the text)

Step 2 (linear and radial, end to end without a GUI) agreed on these
deviations and additions; where they differ from the text above, this note
holds.

- **`validate` rejects, edits and reading clamp.** Section 1 says out-of-range
  values are clamped. `validate(const DevelopState&)` and
  `validate(const LocalAdjustment&)` refuse an out-of-range number, as
  `validate` does for settings (ADR 008); `normalised`, the edit rules and the
  readers clamp.
- **The name rule.** A name is valid UTF-8 made of characters XML 1.0 can
  carry, without control characters (tab and line breaks included, DEL too).
  `validate` and the edits refuse anything else; the readers strip it
  (`storableMaskName`). A character XML cannot hold would make the whole
  sidecar unreadable.
- **Every field is a float.** Positions, radii, angle, feather, opacity and
  each delta are `float` in the model and in the documents, as the settings are.
- **"Every mask past 16" is counted by position.** A reader drops the entries
  from the seventeenth of the stored list on, even when an earlier one was
  dropped for another reason and fewer than 16 survive.
- **The counter is repaired from the ids that were kept.** The stored counter
  is raised above the largest kept id; a dropped mask's id does not count.
- **A newer list blocks every write.** A sidecar holding a list of a version
  newer than `localAdjustmentsVersion` refuses a marks-only write too, not
  only a write of the list, so that the newer list is not lost with its
  version.
- **Presence gating.** The CPU and the shader gate Clarity and Dehaze on the
  amount and on the base together (`applyPresence`, `hasBase`), and Dehaze
  selects its base by the sign of the amount, exactly 0 reading neither. There
  are two Dehaze bases (`hazeFloor`, `hazeMean`) sharing one reduction.
- **The sum is not contracted.** The CPU sum `localSumsAt` is compiled with
  `-ffp-contract=off` (the `arraw` target and what links it), as the shader's
  `precise`, so that masks which cancel cancel exactly on every platform.
- **Thumbnails.** The key of a developed thumbnail covers the masks (without
  the id counter) when there are any.
- **Measured CPU cost** (consequences, "measured in step 2"): a release export
  of a 24 MP (6000 by 4000) 8-bit PNG on 8 cores, CPU device, PNG output, user
  time over three runs: 18.3 to 19.0 s with no mask, 20.3 to 21.3 s with one
  linear mask (Exposure, Contrast, Temperature, Shadows), 27.8 to 29.4 s with
  16 (eight linear, eight radial, each with Exposure, Contrast, a relative
  temperature or tint, Shadows or Highlights). Wall time was 15 to 18 s in all
  three, dominated by the PNG decode and encode. So a mask costs about 0.6 s of
  CPU per 24 MP (all 16: about 10 s), and a photograph with none pays nothing
  (the digests are bit-identical).

## Note, 2026-10-09: the linear and radial masks in the window, as built

Step 3 of the local adjustment plan (`docs/ideas/masks-gui-plan.md`) is in the
window. What was built, and where it departs from section 10:

- **Mask mode.** Photo > Masks, key **M**, a mode over the photograph with
  its own overlay (`MaskOverlay`, a child of `PhotoView`, the view's focus proxy
  while on). It is exclusive with the crop mode: entering the crop mode drops a
  gesture under way and leaves the mask mode; M while cropping leaves the crop
  mode keeping the crop, as C does. Arming the white balance picker leaves it.
  Unlike the crop mode it opens no edit of its own: every gesture is one history
  step (origin Edit), so Undo, Redo, the History dock, the zoom and Paste work
  inside it. Choosing a mask in the list enters it.
- **The Masks group** sits in the develop dock below Crop (superseded by ADR 048: it has a tab of its own) (`MasksPanel`, in
  `nonGeometryGroups_`, so the crop mode disables it). It shares the panel's
  label column and its edit signals; the rows are `SettingSlider`s made from an
  id, the local range and `localPresentationOf` (the new constructor), with ids
  of their own (`local.exposure`) beside the global rows. Black & White hides the
  local Saturation and Vibrance rows, as it does the global ones.
- **Keys in the mode:** Esc cancels a gesture, else disarms the tool, else
  leaves the mode; O toggles the tint; Delete and Backspace delete the selected
  mask; Space with a left drag pans. The wheel, a middle drag and Alt with a
  left drag are the view's. A drag on empty canvas pans, a click there clears the
  selection.
- **Creation** arms a tool (Linear or Radial in the group) and is a drag on the
  photograph: Linear from the press to the release, Radial from the centre to the
  radius as a circle; a click shorter than 4 pixels makes the default size there.
  One step ("Add Linear 1"); the mask is selected from the first move on, and the
  tool disarms.
- **Handles** (of the selected mask) and **pins** (at the centre of the others)
  are grabbed within 10 logical pixels. All the maths runs in the long-edge frame
  (section 4), so a turned, flipped or straightened photograph needs no special
  case. A drag is worked out from the shape at the press and clamped so that
  `withLocalShape` never throws.
- **Public API added** (`include/DevelopedFrame.h`): `DevelopedFrameMap` (the
  affine map between the corrected frame and the developed one, in doubles:
  `CorrectedPosition`, `DevelopedPoint`, `LongEdgePoint`) and `maskCoverage`, the
  weights of a mask over a grid of the developed frame, sharing the engine's
  `maskWeight` (so the tint is what the render applies). The app takes no private
  core header for any of it.
- **The tint** is a red overlay at alpha 0.5 w of the selected mask's shape and
  Invert (not Enabled, Opacity or the deltas), on a grid of half the widget's
  logical size capped at one megapixel, remade on a zero-delay timer when the
  shape, the geometry or the view changes. Off by default, mask mode only.
- **A gesture is cancelled** when the pointer is lost: Esc, a window
  deactivation, hiding, losing the focus, a move without the button held, and by
  the window when the photograph is left, the crop mode entered, or a sidecar
  reloaded. Undo, Redo and a History click during a drag first stop the drag, then
  the session commits it and takes it back.

Where it departs from section 10:

- **No `CropModeController`** exists, so there is no `MaskModeController`
  either: the window owns the mode, as it owns the crop mode (`setMaskMode`,
  `leaveMaskMode`, `selectMask`, `syncMasks`, with the three panel lambdas
  turned into the shared slots `beginEdit`, `updateEdit`, `finishEdit` and
  `cancelEdit`).
- **Space pans in the mask mode only.** Section 10 says "pan stays on Space", but
  the photo view pans with a left drag and knows no Space; outside the mask mode
  that is unchanged (open question 6 of the plan, left open).
- **Renaming** is a double-click in the list (F2 too, while the list has the
  focus, which a click on a row gives up again at once by entering the mode).

Measured (release build, 24 MP generated 6000 by 4000 PNG, eight linear and eight
radial masks with four deltas each, the tint on, 41 updates of a 20 ms drag, the
preview at 1/4): `window.panel` 0.4 ms median (the edit, the panel and the
overlay), `mask.coverage` 2.0 ms median (24 ms at most, the first), the preview
render about 47 to 53 ms median for a handle drag and 47 ms for an Exposure drag,
coalesced to about one render per two updates. On this machine every device is
the CPU: the only Vulkan device is llvmpipe, which `createGpuContext` refuses as
a software rasteriser, so no GPU figures were taken.

## Amended 2026-10-10 after the brush prototype (user)

Plan step 4 built the stroke contract, the rasteriser, the coverage cache and
both stroke encodings, and measured them
(`docs/ideas/brush-prototype-report.md`, reviewed in
`docs/reviews/claude-opus-5-5_2026-10-09_brush-prototype.md`). The user accepted
the preferred option of every recommendation, and the text of sections 6, 7
(brush coverage packing) and 9 (brush strokes) above replaces the provisional
text. Where it differs from the earlier text, it holds:

- **Thin strokes.** A dab is drawn at `max(R, 1.5)` pixels with its flow scaled
  by `(R / R_d)^2`, so a stroke keeps its weight at every raster size.
- **Resolution.** The rendered source's size, one coverage pixel per source
  pixel. A caller opening a photograph should rasterise the displayed size
  first and the full size lazily, or in bands at export (16 masks take 13.4 s
  at 24 MP).
- **Packing.** RGBA8, four masks per texture, a 4x4 Bayer dither offset per
  mask, applied by the CPU when it quantises.
- **Encoding.** Base64 of delta-encoded points. The text form was measured and
  rejected (2.78 times larger, 2.48 times slower to read).
- **Caps.** 10 000 points per stroke, 2 000 strokes and 100 000 points per mask;
  swept area at most 4 and at most 2 000 000 dabs per mask; radius 0.0005 to 1.
- **Cache.** Float tiles of 128 pixels, LRU on 512 MiB, serving the window's
  sizes; export rasterises outside it. The live stroke repaints only its new
  dabs. `Result::dirty` is a hint; a GPU upload compares tile pointers.
  (Step 5.2 departs from "compare tile pointers": every tile carries a serial
  number unique in the process, assigned when it is made or cloned for painting,
  and a ladder's residency compares serials. A freed tile's address can be
  reused, and keeping old grids alive to prevent that would defeat the budget.)

## What step 5 settled (2026-10-10)

Step 5 built the brush end to end without a GUI (plan:
`docs/ideas/brush-end-to-end-plan.md`; review:
`docs/reviews/claude-opus-5-5_2026-10-10_brush-end-to-end-plan.md`). The
decisions the earlier text left open, and where the build differs from a literal
reading of it:

- **Dither phase.** A brush's 4x4 Bayer phase is its index in
  `state.localAdjustments`, so no two masks of one state dither in step. Coverage
  is quantised to 8 bits by `floor(m * 255 + threshold)`; 0 gives 0 and 1 gives
  255 exactly, so outside every stroke the pixel takes the global path bit for
  bit. The CPU reads the host RGBA8 planes, the GPU the textures made from them.
- **Residency lives in the ladder.** The engine owns one process-wide float
  cache (512 MiB, 128-pixel tiles); the `CheckpointLadder` that renders owns the
  packed planes (host, and textures on a GPU ladder). Pending upload rectangles
  survive a cancel and a CPU render through the same ladder.
- **Serials, not pointers.** Every tile carries a serial number unique in the
  process; a ladder repacks and uploads only tiles whose serial changed. No ABA,
  and old grids need not be kept alive.
- **Direct renders.** Up to `retainedCoveragePixels` (2048 by 2048) they go
  through the cache and are retained. Above it (an export), a hit-only lookup,
  else a banded raster in row buckets of 64 straight into fresh RGBA8 planes;
  nothing is retained. The result equals quantising the reference rasteriser bit
  for bit, for any thread count and band split.
- **Progress.** `ProgressStep::Coverage` ("Painting brush masks...") sits
  between `Context` and `Pointwise`.
- **Rasteriser and list versions.** `brushRasteriserVersion` is 1;
  `localAdjustmentsVersion` stays 1 (the builds of steps 2 and 3 were never
  released). A future rasteriser 2 must come with list version 2, so that an
  older build reads the list "as far as it is understood" and refuses to write
  the sidecar back (section 9) instead of dropping the mask and saving.
- **Reading rules (section 9).** A stroke that cannot be read (bad base64, a
  non-finite number, no points) in an otherwise good brush is dropped and the
  rest kept, with one warning per mask and reason. This deviates from a literal
  reading of section 9 ("a malformed entry, a non-finite number" drop the entry);
  the user chose (1a). Numbers out of range are clamped; points past 10 000 in a
  stroke are cut by the decoder; strokes past the caps or a budget are dropped
  from the first that passes it on, and the cap on strokes counts them by their
  position in the document.
- **`info --json`.** It writes the full strokes of a brush (decision 7a).
- **Python.** `Stroke`, `BrushMask`, `Photo.add_brush_mask`,
  `Photo.with_brush_stroke` (appending is `withStrokeAppended`) and
  `with_local_adjustment(shape=BrushMask(...))` (replaces the strokes). The
  settings JSON of a whole state is not exposed to Python; brushes round-trip
  through the sidecar there.
- **The tint is drawn on the GUI thread (accepted exception).** The red tint of
  a selected brush (O) is drawn by `maskCoverage` from the shared cache at a
  pyramid size no coarser than the grid. Usually a cache hit, worst case about a
  second. This is an accepted exception to keeping heavy work off the GUI thread
  (user decision 6b); step 6 may move it off.
- **The coarser first render.** When a level-0 window render would draw a
  brush's coverage from nothing (neither in the ladder's residency nor in the
  cache, whole or as a list it extends), the window first renders and shows
  level 1, then level 0 (user decision 9b). Delta drags, undo and appended
  strokes never pay the second render.
- **Memory at a 1:1 view with many brushes** is accepted: the cache, the ladder's
  host planes and, on the GPU, the textures (366 MiB each for 16 masks at 24 MP).

## Note, 2026-10-10: the brush in the window, as built

Step 6 of the local adjustment plan (`docs/ideas/brush-gui-plan.md`, sub-steps 6.1
to 6.6). What the window does, and what a long painting session measured.

**What was built**

- **Tool and creation.** A checkable Brush button in the Masks tab arms the tool;
  the first stroke with no brush selected makes the mask in one history step
  ("Add Brush 1"), later strokes are "Paint Brush 1". While it paints, pins are
  hidden and a left drag paints. Choosing a brush in the list arms the tool;
  unchecking it returns a drag to panning.
- **Settings and keys.** Size (a radius in long-edge units, on a logarithmic
  slider), Hardness, Flow and an Erase toggle, kept in `QSettings` under
  `brush/`. `[` `]` scale the size by 1.25, `{` `}` move the hardness by 10 %,
  `E` flips Erase, Alt at the press erases that stroke. They are window shortcuts
  (`docs/keybindings.md`).
- **Pointer to storage.** View to developed to upright to corrected as before, then
  the identity `sensorFrom` until lens corrections (ADR 009). One stroke is one
  begin, update, commit (ADR 022); each update appends the partial stroke.
- **The tail method in the cache.** `BrushCoverageCache` has a fifth lookup,
  `Grown`: a list whose last stroke grew repaints only the new dabs and replaces
  its parent entry. Every draw of a last stroke, a `Miss` included, leaves a
  growable entry. A ladder repacks and uploads only the tiles whose serial
  changed.
- **Paced requests.** While `MaskOverlay::stroking()` and for the commit, a request
  is `Supersede::Queue`: a render in flight finishes and is shown, the newest
  request runs next. No thumbnail until the commit.
- **Cursor and tint.** A ring of the brush's radius anchored to the photograph, a
  dashed core at the hardness, "-" when erasing. O shows the tint, which follows
  each update and repaints only the stroke's new area; it shows by itself while
  the painted brush contributes nothing.
- **Instrumentation.** Spans `brush.update` (`MainWindow::updateEdit` while
  stroking, noting the request it made), `overlay.paint` (`MaskOverlay`), and a
  note on `cpu.coverage` with the raster size and the tiles it packed.

**Measurements.** Machine: Intel Core i7-7700HQ (4 cores, 8 threads), 31 GiB,
Linux 7.2, offscreen Qt, release build, CPU backend (`ARRAW_PREVIEW_DEVICE=cpu`;
the GPU is llvmpipe, which the app refuses). The GPU run is **not measured**: no
hardware GPU here; lavapipe checks correctness only. Harnesses, both hidden
tags: the engine bench B9 (`arraw-tests "B9*"`) and the window session
(`arraw-widget-tests "Brush painting session"`, with `QT_SCALE_FACTOR=2` for the
second ratio). The window session has 15 masks first (14 of B2's realistic
brushes and a radial, from a sidecar), a brush of its own, then 60 strokes of 120
moves at 120 Hz at fit (tint off), 20 undos and 20 redos, 10 strokes at 1:1, and
20 strokes at fit with the tint on. The view is 864 by 717 pixels, so the shown
level is 1500 by 1000 at ratio 1 (a quarter of the 24 MP frame) and 3000 by 2000
at ratio 2 (a half).

B9 (engine, one ladder, 15 brushes and the one painted, noisy: nothing else ran
beside it):

| Session | Updates | Whole render median / p95 | Coverage step median | Tiles packed median / max | Cache max | Misses / evictions |
|---|---|---|---|---|---|---|
| A, 1500x1000, 100 strokes | 3131 | 112 ms / 145 ms (q4) | 0.57-0.66 ms | 4 / 9 | 165 MiB | 0 / 0 |
| A2, 3000x2000, 30 strokes | 986 | 566-576 ms / 598 ms | 1.4-1.5 ms | 9 / 16 | 392 MiB | 0 / 0 |
| B, 6000x4000, 10 strokes | 379 | 2.33 s / 2.41 s | 2.5-3.2 ms | 25 / 49 | 512 MiB | 0 / 10 |
| C, 1500x1000, new brush, 20 strokes | 719 | 88 ms | 0.65 ms | | 39 MiB | 20 (one per stroke) / 0 |

All of B9's asserts pass (the last render equals a direct render bit for bit; one
cache entry gained per stroke at most; no `Miss` during strokes in A and A2; an
undo is a `Hit` that packs the undone stroke's tiles). Against §11.1's targets:
the Coverage step (A at most 1 ms: met; B at most 3 ms: met in the later
quarters, **missed** in the first, 3.2 ms), the last quarter's p95 within 1.2 times the
first's (met: 1.12, 1.00, 0.99), the cache at most 512 MiB (met, at the limit in
B), an undo no slower than a delta edit (met: 113 against 106 ms, 560 against
554 ms). **Missed:** the whole render, 60 ms median and 90 ms p95 at A: it is 112
and 145 ms, flat over the session (no slowdown). That is the pointwise and
develop cost of the whole level, not the cache (the Coverage step is about 1 % of
it); the target was set without a measurement of 16 masks with two deltas each.

Window session, ratio 1, CPU (targets of §11.2; the first of two runs, which agreed within
10 % except for the stalls):

| Metric | Measured | Target | |
|---|---|---|---|
| GUI time per update (60 strokes, 7191 updates) | median 1.76 ms, p99 14.7 ms | 1.5 / 5 ms | missed |
| Longest GUI stall | 24 to 45 ms (tint off), 74 to 90 ms (tint on), two runs | 16 / 24 ms | missed |
| Latency, update to picture | median 291 ms, p95 381 ms (tint on 301 / 399) | 100 / 160 ms | missed |
| Renders shown per second | 5.1 (tint on 4.6) | at least 10 | missed |
| Tint `mask.coverage` | median 1.64 ms, p95 5.4 ms | 4 / 8 ms | met |
| Commit, release to the last result | median 289 ms, p95 362 ms; one render is 187 ms | one render | missed |
| Undo (20 strokes back) | 183 ms (redo 184 ms), cache `Hit`s only, at most 26 tiles packed, never above the undone stroke's | one render, `Hit`s only | met |
| Cache at fit | 0 `Miss`, 0 evictions, 188 MiB | none | met |
| Memory (resident set) | 606 MiB after the 15 masks, 640 MiB before fit, 754 MiB after fit; 2255 MiB at 1:1; 1174 MiB back at fit | reported | |

A render is 187 ms at this level (the plan expected about 100 ms), so with one
render in flight and one queued, the picture trails the hand by about 1.5 to 2
renders: 290 ms, 5 pictures a second. The commit costs the render in flight and
the queued one (1.5 renders), not one.

Ratio 2 (the same session, 1728 by 1434 device pixels, level 3000 by 2000):
render 816 ms; GUI time per update median 3.3 ms, p99 21 ms; longest stall 49 ms
(tint on 66 ms); latency median 1322 ms, p95 1634 ms; 0.8 pictures a second;
commit 1229 ms; undo 754 ms (`Hit`s only, at most 64 tiles packed); tint median
1.7 ms, p95 6.4 ms. **Sixteen brushes do not fit the 512 MiB at this level:** 15
evictions at fit, 11 more with the tint on, and no `Miss` at fit; the cache sits
at its limit (512 MiB). Resident set 1060 MiB after the 15 masks, 1450 MiB before
1:1.

1:1 (10 strokes, reported only): render 2.4 s at ratio 1 and 2.9 s at ratio 2;
GUI time per update median 7.9 ms (ratio 1) and 3.5 ms (ratio 2), p99 27 to 29
ms; latency median 4.1 and 5.0 s (p95 20 to 22 s at ratio 1, five times the median); the cache evicts (100 and 85 evictions, 15
`Miss`es: the base brushes, redrawn at the next level) and the resident set peaks
at 2.3 and 2.5 GiB. The first fit render after it redraws what 1:1 evicted
(2 to 3 `Miss`es, 11 evictions at ratio 2). The picture follows the hand at about one render per 2.4 s.

**What the numbers say.** The brush is correct and cheap where it should be: the
cache, the tail method, the tint and the tile-wise upload cost a millisecond or
two per update, and an undo is a cache hit. What is slow is the whole shown level
re-rendered through the pointwise pass for every picture (ADR 025's limit),
which is 190 ms at the fit view at ratio 1, 0.8 s at ratio 2 and 2.4 s at 1:1,
all on the CPU. The GUI-thread figures miss their targets: the median of an update is
1.76 ms against 1.5 ms (a small miss), the p99 and the stalls by far; the likely
cause is a `window.result` (the conversion and the repaint of a whole picture)
landing inside the stroke, but that is not measured (the session does not print
those spans). B9 renders its level in 112 ms and the window in 187 ms at the same
level; that gap is unexplained, so (c) may gain less than the cost of the
pointwise pass alone suggests. **Q6's follow-up is the user's pick:**
(a) leave it, (b) render the stroke through a coarser level and show the full
level after the release, (c) restrict the pointwise pass and the geometry to the
stroke's dirty rectangle in the ladder (ADR 025's future work, its own ADR and
plan). The numbers favour (c): the cost is per picture, not per dab, and a dab
touches 4 to 9 tiles of 128 pixels. A GPU would shift the CPU fallback's role
but is not measured here.

**Departures from section 10 and the plan** (where the build differs from the
text)

- B9 renders a generated source at the level's size rather than a 6000 by 4000
  frame through its pyramid (14 realistic brushes, a radial and the painted
  brush), so its render times are of the level and not of the window's.
- The window session reads the 15 masks from a sidecar, not through the session's
  `setState`; GUI time per update counts the `overlay.paint` spans that begin
  within 20 ms after an update and before the next; latency pairs an update with
  the first `window.result` of at least the request it noted, without telling a
  provisional result (none arrives while stroking on a cached brush); an undo
  packs at most the tiles of the undone stroke's bounding box (an upper bound,
  where B9 checks the exact serials).
- The window session asserts no `Miss` at fit at either ratio (since 2026-10-16;
  at ratio 2 the margin is thin, see that note); it asserts no eviction only at
  ratio 1, and reports the rest.

**2026-10-11: Q6 (b), a coarser picture while a stroke is under way.** The user
picked (b). While `MaskOverlay::stroking()` and not the commit's request,
`MainWindow` sets `PreviewView::reduced`, whatever the window's size. The renderer
then raises the pyramid level its usual rule picked until the shown part holds at
most `strokePreviewPixels` (400,000 pixels, about a quarter of the 1.5 MP that cost
187 ms), if that level is above 0; no output size is scaled (the level loop decides
alone, and a covering level at fit 864 by 717 would still be 1500 by 1000). A view
whose full level is 0 (1:1 and beyond) is not reduced: the coarse and the full
level would evict each other's coverage there, and a coarse picture magnified is
drawn unsmoothed. The region is unchanged, so the picture stays aligned with the tint
and the cursor; `PhotoView` draws a result scaled to its region. A reduced request
gets no coarser stand-in. The commit's request, and everything outside a stroke,
stay full size; the GPU follows the same rule (not measured: lavapipe only, and the
level switch at each stroke start and commit may re-upload the coverage tiles). The
tail method works at the smaller level: it has its own cache entries (`grown` 774
at fit).

Measured as above (release, CPU, the same session; before in brackets):

| Metric (fit) | Ratio 1 | Ratio 2 |
|---|---|---|
| Render | 72 ms (187) | 74 ms (816) |
| Latency, median / p95 | 111 / 153 ms (291 / 381) | 110 / 381 ms (1322 / 1634) |
| Renders shown per second | 13.1 (5.1) | 12.8 (0.8) |
| GUI time per update, median / p99 | 0.77 / 18 ms (1.76 / 14.7) | 1.29 / 19 ms (3.3 / 21) |
| Longest GUI stall | 23 ms (24 to 45) | 33 ms (49) |
| Commit, release to last result | 280 ms (289) | 962 ms (1229) |
| Tint on: latency median / pictures per second | 116 ms / 13.0 (301 / 4.6) | 112 ms / 12.5 |

Latency now meets its p95 target at ratio 1 (the median, 111 ms, misses 100 ms
by a little) and the picture rate meets 10 a second. The commit is still a render
or two behind the release (the render in flight and the queued one finish first).

**Cache.** At ratio 1 and fit painting causes no eviction and no `Miss` (264 MiB;
434 MiB with the tint). At ratio 2 it did: the full level (3000 by 2000) was
already at the limit, and the coarse level's entries pushed more of it out: 362
`Miss`es and 441 evictions at fit (before: 0 and 15), so a commit redrew about
six brushes (median 1.0 s, p95 4.7 s on the run that found it; before 1.2 s). The
2026-10-16 note below fixes that. At 1:1 the first version of
this note reduced too and was much worse (commit about 21 s); with level 0 left
alone it is as before: ratio 1 latency median 4.2 s and commit 3.0 s (before 4.1 s
and 2.6 s), ratio 2 5.0 s and 3.7 s.

**Re-measured after the review fixes (same session):** fit ratio 1 render 73 ms,
latency 112 / 155 ms, 13.1 pictures a second, commit 276 ms; ratio 2 latency
115 / 416 ms, 12.3 a second.

**2026-10-16: the cause of the ratio-2 misses was stale Extended parents, not the
coarse level.** At ratio 2 the full level (3000 by 2000) holds the 14 dense preset
brushes in about 312 MiB; the coarse level takes only about 22 MiB. The rest went to
the Extended parents of the brush being painted: an Extended entry does not replace
its parent, and the prefix loop in `coverage()` touched every prefix it passed, so up
to 59 dead parents (about 152 MiB held only by them) were younger than the idle preset
brushes and the LRU evicted the presets instead. Now the entry an Extended builds on is
marked `superseded`, loses its settled grid, and is evicted before any live entry; a
Hit, ContentHit or `find` on it (an undo) makes it live again; only the best base is
touched. Output is unchanged and the budget stays 512 MiB. The tests cover the order
of eviction, a stray touch on a live prefix, and the three ways an undo reaches a
parent (`coverage` Hit, `find`, an equal list behind another pointer).

Measured on the same machine in one sitting (release, CPU, ratio 2, fit; two runs
before, from the code of `main`, one after; an earlier run of the change in
brackets):

| Ratio 2, fit | Before | After |
|---|---|---|
| `Miss` lookups | 376 | 0 |
| Evictions | 455 | 38 (36, 37) |
| Commit median / p95 | 491 and 521 / 2292 and 2320 ms | 512 / 534 ms (511 / 535, 520 / 546) |
| Latency p95 | 246 and 264 ms | 98 ms (102, 135) |
| Undo (Ctrl+Z to result) | 402 and 463 ms | 402 ms (410, 423), 20 of 20 `Hit` |
| Cache at the end of fit | 511.6 MiB | 508.4 MiB |

The commit median did not move (about 0.5 s either way; the 1.0 s median in the
Cache paragraph above is from the run that found the problem, when it was slower):
only its tail did, since the commits that redrew brushes were the slow ones. What is
left of a commit is rendering the 6 MP level plus drawing the new stroke once at that
level (`extended` is 120 at fit, so not every lookup is a `Hit`); the undo, all
`Hit`s, takes 402 of the 512 ms. Ratio 1 is unchanged (0 misses, 0 evictions).

The 38 evictions are expected to be mostly superseded parents, which is what the
order is for, but nothing counts that (no counter separates live from superseded
evictions). The cache sits at 508 to 511 of 512 MiB, so `CHECK(misses == 0)` at
ratio 2 has under 4 MiB of margin. With the tint on there are still 16 `Miss`es and
9 evictions (11 before), which the session does not assert. At 1:1 and ratio 2,
evictions went from 83 to 136 (misses 15 either way), and the session shows no
change there: latency median 2311 and 2515 ms before, 2324 after; commit median 2485
and 2141 ms before, 2404 after.

A superseded parent that an undo revives stays live, without a settled grid, even if
a redo then supersedes it again: a session with a lot of undo and redo brings back
some dead-parent pressure. Accepted; flagging by a test at eviction (a strict prefix
of another held entry) would remove it if it ever shows.

Step 6 is closed with this (user, 2026-10-16): a commit of about 0.5 s at ratio 2,
the render of the 6 MP level, is accepted as a known limit.

## Amendment, 2026-10-18: `sensorFrom` is no longer the identity

[ADR 050](050-lens-corrections-are-a-stage-between-noise-reduction-and-the-chain.md): with distortion on, `sensorFrom(lens, corrected)` inverts the radial table
for the pointer path, and the brush coverage is drawn in the corrected frame by
mapping each stroke's dab centres forward. The `BrushCoverageCache` key gains the
lens block. Linear and radial masks are unchanged.

## Note, 2026-12-11 (the base look)

[ADR 060](060-a-base-look-is-a-gain-and-a-curve-under-the-tone-controls.md): the base look is global; there is no per-mask look. A mask's local Contrast pivots on the
look's image of grey (`contrastPivot` of the plan), as the global one does, so a mask of strength
k on the whole frame equals the global control.
