# a block on the agent with about 50 ms of work per frame (200 Blur at 1280x720): the work is much
# longer than the network's round trip and the transfer
Import(ScriptDir() + "_config.avsi")
LoadPlugin(MPP_DLL)
MP_Pipeline("""
function BlurN(clip c, int n) { return n <= 0 ? c : BlurN(c.Blur(1.0), n - 1) }
### remote: """ + REMOTE_HOST + """
ColorBars(width=1280, height=720, pixel_type="YV12").Trim(0, """ + String(BENCH_FRAMES - 1) + """).ShowFrameNumber()
BlurN(200)
### ###
""")
