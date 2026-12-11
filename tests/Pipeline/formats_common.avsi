# Pixel format transfer test helpers (AviSynth+ with the interface V13 formats; formats 16..31:
# the interface V15 16 bit float formats), imported by the master script and (via FormatsImport)
# by the slave process.

global FORMATS_FRAMES = 800
global FORMATS_COUNT = 32 # FormatsMake variants, 8 per scenario

# YUVA444P16 source, every plane has its own content, alpha too; changes per frame.
# Width 344: plane rows are not multiples of the 64 byte frame alignment.
function FormatsBase()
{
  c = ColorBars(width=344, height=96, pixel_type="YUV444P16").Trim(0, FORMATS_FRAMES - 1)
  c = ScriptClip(c, function[](clip c) { c.Subtitle(String(current_frame), size=40, x=current_frame % 300) })
  return c.AddAlphaPlane(c.ExtractY().FlipVertical())
}

# test format i (FORMATS_COUNT formats), made from FormatsBase(); the conversions keep the
# alpha of the source, n has none
#   0..2   YA8, YA16, YAS          3..5   YUV440, YUV440P10, YUVA440P16
#   6..9   YV411, YUV411P12, YUV411PS, YUVA411P10
#   10..13 YUV9, YUV410P16, YUVA410, YUVA410PS
#   14, 15 YUVA444P16, Y10
#   16..31 16 bit float: see FormatsMakeHalf
function FormatsMake(clip b, int i)
{
  # Select evaluates every argument: the 16 bit float conversions only on a core that has them
  if (i >= 16) {
    return FormatsMakeHalf(b, i - 16)
  }
  n = b.RemoveAlphaPlane()
  return Select(i, \
    b.ConvertToYA(bits=8), \
    b.ConvertToYA(bits=16), \
    b.ConvertToYA(bits=32), \
    n.ConvertToYUV440(bits=8), \
    n.ConvertToYUV440(bits=10), \
    b.ConvertToYUVA440(bits=16), \
    n.ConvertToYUV411(bits=8), \
    n.ConvertToYUV411(bits=12), \
    n.ConvertToYUV411(bits=32), \
    b.ConvertToYUVA411(bits=10), \
    n.ConvertToYUV410(bits=8), \
    n.ConvertToYUV410(bits=16), \
    b.ConvertToYUVA410(bits=8), \
    b.ConvertToYUVA410(bits=32), \
    b, \
    n.ConvertToY().ConvertBits(10))
}

# 16 bit float format i (AviSynth+ interface V15), made from FormatsBase()
#   0..7   YUV420PH, YUV422PH, YUV444PH, YUV440PH, YUV411PH, YUV410PH, YH, YAH
#   8..15  RGBPH, RGBAPH, YUVA420PH, YUVA422PH, YUVA444PH, YUVA440PH, YUVA411PH, YUVA410PH
function FormatsMakeHalf(clip b, int i)
{
  n = b.RemoveAlphaPlane()
  return Select(i, \
    n.ConvertToYUV420(bits=16.0), \
    n.ConvertToYUV422(bits=16.0), \
    n.ConvertBits(16.0), \
    n.ConvertToYUV440(bits=16.0), \
    n.ConvertToYUV411(bits=16.0), \
    n.ConvertToYUV410(bits=16.0), \
    n.ConvertToY(bits=16.0), \
    b.ConvertToYA(bits=16.0), \
    n.ConvertToPlanarRGB(bits=16.0), \
    b.ConvertToPlanarRGBA(bits=16.0), \
    b.ConvertToYUVA420(bits=16.0), \
    b.ConvertToYUVA422(bits=16.0), \
    b.ConvertBits(16.0), \
    b.ConvertToYUVA440(bits=16.0), \
    b.ConvertToYUVA411(bits=16.0), \
    b.ConvertToYUVA410(bits=16.0))
}

# script line importing this file, to be put in front of a slave block
function FormatsImport()
{
  return "Import(" + Chr(34) + ScriptDir() + "formats_common.avsi" + Chr(34) + ")" + Chr(10)
}

# planes of c as Y clips: Y; Y A; Y U V; Y U V A; planar RGB(A): R G B (A)
function FormatsPlanes(clip c)
{
  n = NumComponents(c)
  if (IsPlanarRGB(c) || IsPlanarRGBA(c)) {
    return n == 3 ? [c.ExtractR(), c.ExtractG(), c.ExtractB()] : [c.ExtractR(), c.ExtractG(), c.ExtractB(), c.ExtractA()]
  }
  return n == 1 ? [c] : \
         n == 2 ? [c.ExtractY(), c.ExtractA()] : \
         n == 3 ? [c.ExtractY(), c.ExtractU(), c.ExtractV()] : \
                  [c.ExtractY(), c.ExtractU(), c.ExtractV(), c.ExtractA()]
}

# one line per frame: "<n> OK" when every plane of every transferred clip equals the local one;
# bad: the labels of the differing planes
function FormatsCheckLine(int n, string bad)
{
  return String(n) + (bad == "" ? " OK" : " FAIL" + bad)
}

# The WriteFile expression: the runtime functions (LumaDifference) are evaluated in the
# expression itself. WriteFile sets current_frame in the caller's variable frame, a script function
# does not see it (unless a plugin like GRunT sets it as a global, as on many Windows installations).
function FormatsCheckExpression()
{
  bad = ""
  for (k = 0, ArraySize(FORMATS_REMOTE) - 1) {
    bad = bad + (k > 0 ? " + " : "") + "(LumaDifference(FORMATS_REMOTE[" + String(k) + "], FORMATS_LOCAL[" + String(k) + "]) != 0.0 ? " \
      + Chr(34) + " " + FORMATS_LABEL[k] + Chr(34) + " : " + Chr(34) + Chr(34) + ")"
  }
  return "FormatsCheckLine(current_frame, " + bad + ")"
}

# Runs formats first .. first+7 through one slave (a process exports at most 8 clips) and
# returns the checking clip, writing LOG_DIR + name + ".log"; platform: of the slave (default: same);
# dll: the AviSynth library of the slave ("### dll", default: the installed one)
function FormatsRun(int first, string name, string "platform", string "dll")
{
  script = (Defined(platform) ? "### platform: " + platform + Chr(10) : "") + (Defined(dll) ? "### dll: " + dll + Chr(10) : "") \
    + FormatsImport() + "b = FormatsBase()" + Chr(10)
  exports = ""
  for (k = 0, 7) {
    script = script + "f" + String(k) + " = FormatsMake(b, " + String(first + k) + ")" + Chr(10)
    exports = exports + (k > 0 ? ", " : "") + "f" + String(k)
  }
  script = script + "f0" + Chr(10) + "### export clip: " + exports + Chr(10) + "### ###" + Chr(10)
  # main block: a block result must be a clip, the received clips go into a global
  script = script + "global FORMATS_RECEIVED = [" + exports + "]" + Chr(10) + "f0" + Chr(10)
  received = MP_Pipeline(script)
  return FormatsVerify(received, FORMATS_RECEIVED, first, name)
}

# remote: the 8 clips received from the slave, formats first .. first+7
# pipeline: the MP_Pipeline clip, the result is made from it to keep the pipeline alive
function FormatsVerify(clip pipeline, val remote, int first, string name)
{
  b = FormatsBase()
  r = []
  l = []
  lab = []
  for (i = 0, 7) {
    rc = remote[i]
    lc = FormatsMake(b, first + i)
    Assert(PixelType(rc) == PixelType(lc), "format " + String(first + i) + ": received " + PixelType(rc) + ", expected " + PixelType(lc))
    rp = FormatsPlanes(rc)
    lp = FormatsPlanes(lc)
    for (p = 0, ArraySize(rp) - 1) {
      r = ArrayAdd(r, rp[p])
      l = ArrayAdd(l, lp[p])
      lab = ArrayAdd(lab, PixelType(lc) + "/" + String(p))
    }
  }
  global FORMATS_REMOTE = r
  global FORMATS_LOCAL = l
  global FORMATS_LABEL = lab
  return pipeline.ConvertToY().ConvertBits(8).WriteFile(LOG_DIR + name + ".log", FormatsCheckExpression())
}
