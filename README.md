Usage
=====

    vsfm.TextSubMod(clip clip, string file[, int charset=1, float fps=-1.0, string vfr='', int accurate=0])
    vsfm.VobSub(clip clip, string file)

* clip: Clip to process. Only YUV420P8, YUV420P10, YUV420P16 and RGB24 are supported.
* accurate: 1: enable accurate render for 10/16bit (~2x slower). / 0: disable (default)

MOD precision changes since d7e24cb
=====

These changes are shared with the VSFilterMod mode of xy-VSFilter.
Scripts that worked around earlier rounding may need adjustments.

* Fractional `\fs`, relative font sizes and `\fsvp` survive interpolation.
  Vertical spacing truncates toward zero in eighth-pixels. GDI measures
  and draws `\frs` at the same tenth of a degree.
* `\k`, `\K`, `\kf` and `\ko` accumulate centiseconds in 100 ns ticks.
  Two `\k1.25` tags give 25 ms. `\kt` sets the absolute karaoke time.
  Explicit `\t` times use whole milliseconds. Nested transforms restore
  the enclosing clock.
* Motion runs in script space before positioning on the eighth-pixel grid.
  Constant coordinates stay fixed through curves and radial motion.
  Angles wrap after interpolation, preserving multi-turn animation.
  Remove compensating offsets for rotation drift and stationary axes.
* Rectangular clips round down after scaling. A left edge of 20.5 at
  4× output starts at 82. `\movevc` offsets truncate toward zero at sampling.
  Drawings and vector clips snap to 1/64 pixel after scaling. `\pbo` keeps
  fractional values. Adjacent B-spline segments share the same endpoint.
* `\rnd` and `\jitter` use the final interpolated ranges in eighth-pixels.
  The jitter clock uses 100 ns ticks, so 33.9 ms gives 339,000 ticks.
  Numeric overrides that parse as infinity or NaN use zero.
* `\be` applies whole passes followed by a fractional pass. `\be1.5`
  differs from both `\be1` and `\be2`. Fractional strengths also survive
  saving and reopening a style. `\blur0.33` leaves the gradient bounds
  unchanged. If the effect cannot be allocated, the unblurred shape remains.
* Constant gradients match solid colors and opacity during fades.
  Direct BGR32 rounds each layer once with a denominator of 255.
  White at `\1a&H80&` over gray 128 now gives 191. Reverse karaoke
  respects the primary and secondary paints, including images.
* Perspective uses a camera distance of 312.5 layout pixels. Equivalent
  `\p1` and `\p2` drawings, text and opaque boxes share that distance.
  Flat paths skip perspective division. The `\z` and `\rndz` tags still
  contribute depth.
* Set both `LayoutResX` and `LayoutResY` in `[Script Info]` to specify
  the layout canvas. Missing or invalid pairs use the video dimensions.
  `PlayResX` and `PlayResY` still define the script coordinates. Projection,
  blur and unscaled borders and shadows use layout pixels. Scaling to
  the output can differ on the two axes.
  A full-canvas clip includes the last row and column even at fractional
  output scales. If both outline radii round to zero, the shadow follows
  the glyph or drawing, as it does with `\bord0`.
* Image offsets animate before truncation to whole pixels. Omitting
  the target offsets in `\t` animates back to (0,0). PNG alpha and
  layer opacity multiply with nearest-integer rounding. Relative PNG
  names resolve in the last matching `[Graphics]` entry, the working
  directory, the host resource directory, then the subtitle directory.
* Static rotations use a more accurate value of π. Edges and multicolor
  gradients may differ slightly from reference frames made with older builds.
* Transforms preserve the order of floating-point operations before rounding
  to the 1/64-pixel grid. This can change antialiased edges with `\distort`.
* Overlapping outlines within a glyph or drawing count each subpixel once.
  This removes dark spots where thick outlines meet between thin strokes.
* Explicit karaoke boundaries survive even if the duration rounds to zero.
  A full-width rectangular clip includes the last output column.
* A transform selects its image at the start time and animates the offsets.
  To display it earlier, set the image before the transform. Transparent
  texels reveal the video inside an outlined glyph. The first texture
  column now uses the same vertical interpolation as the rest.

Rendering changes since 990ae2b
=====

* A solid color after a gradient keeps its intended opacity. Animated
  transitions to a solid color preserve red and blue, including the `\c`
  shorthand for `\1c`.
* Rotated jitter produces the same frame after a seek as during playback.
* `\moves3` and `\moves4` now follow the curve even when the first two points
  coincide. Use `\pos` to keep the subtitle stationary.
* The last two arguments of six-argument `\org` and `\movevc` are milliseconds
  at any resolution. Remove any time scaling used to compensate for older builds.
* Vector clips align with rectangles. Translating a mask preserves the
  first row and column, and `\movevc(0,0)` leaves it unchanged.
* Fixed origins and clip offsets stay still throughout the cue. A scroll
  effect no longer moves its own clipping or fade mask.
* CSRI rounds timestamps to the nearest 100 ns tick so a cue is visible
  at its start and hidden at its end.
* The karaoke sweep (`\kf` and `\K`) follows the transformed path. Adding
  blur or an outline keeps the divider in place. A clipped syllable keeps
  its secondary color until the divider reaches the visible part.
* `\pos(60,80,4)` now matches `\pos(60,80)\z4`.
* Image fills use the current layer opacity, including fades. Loading a PNG
  before or after setting the layer alpha gives the same result.
* Inline `\fscx` and `\fscy` keep fractional percentages, including targets
  inside `\t`. Use integer values to retain the previous truncation.

Knowing Issues
=====
* Opentype font (such as Source Han Sans) has a much smaller size when displayed vertically (used like @Source Han Sans). (subtitle renders which origin from VSFilter use GDI to render fonts, but GDI performs badly on opentype fonts.)

Use VSFilterMod in MPC-BE
====
1. run `regsvr32.exe VSFilterMod.dll` with administrator privileges
2. Select "VSFilter/xy-VSFilter" on the select of Options/Subtitles/Subtitle renderer