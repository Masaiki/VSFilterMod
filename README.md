Usage
=====

    vsfm.TextSubMod(clip clip, string file[, int charset=1, float fps=-1.0, string vfr='', int accurate=0])
    vsfm.VobSub(clip clip, string file)

* clip: Clip to process. Only YUV420P8, YUV420P10, YUV420P16 and RGB24 are supported.
* accurate: 1: enable accurate render for 10/16bit (~2x slower). / 0: disable (default)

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