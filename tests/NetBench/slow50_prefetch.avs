# slow50 with the block working ahead on its own ("### prefetch: 4, 0": up to 4 frames computed
# ahead of the requests, forward only)
Import(ScriptDir() + "_config.avsi")
LoadPlugin(MPP_DLL)
MP_Pipeline("""
function BlurN(clip c, int n) { return n <= 0 ? c : BlurN(c.Blur(1.0), n - 1) }
### remote: """ + REMOTE_HOST + """
### prefetch: 4, 0
ColorBars(width=1280, height=720, pixel_type="YV12").Trim(0, """ + String(BENCH_FRAMES - 1) + """).ShowFrameNumber()
BlurN(200)
### ###
""")
