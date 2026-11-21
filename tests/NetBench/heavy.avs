# a slow filter on the agent (a few ms per frame): the read-ahead overlaps its work with the transfer
Import(ScriptDir() + "_config.avsi")
LoadPlugin(MPP_DLL)
MP_Pipeline("""
### remote: """ + REMOTE_HOST + """
ColorBars(width=1280, height=720, pixel_type="YV12").Trim(0, """ + String(BENCH_FRAMES - 1) + """).ShowFrameNumber()
Blur(1.0).Blur(1.0).Blur(1.0).Blur(1.0).Blur(1.0).Blur(1.0).Blur(1.0).Blur(1.0)
### ###
""")
