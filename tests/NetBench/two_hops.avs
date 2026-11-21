# a local source block, a remote block reading it (reverse connection), the host reading that one:
# every frame crosses the network twice
Import(ScriptDir() + "_config.avsi")
LoadPlugin(MPP_DLL)
MP_Pipeline("""
ColorBars(width=1280, height=720, pixel_type="YV12").Trim(0, """ + String(BENCH_FRAMES - 1) + """).ShowFrameNumber()
### ###
### remote: """ + REMOTE_HOST + """
Invert()
### ###
""")
