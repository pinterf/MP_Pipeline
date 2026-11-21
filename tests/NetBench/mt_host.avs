# one_hop with a multithreaded host: Prefetch(4) after the pipeline, the threads ask for the frames
# out of order
Import(ScriptDir() + "_config.avsi")
LoadPlugin(MPP_DLL)
MP_Pipeline("""
### remote: """ + REMOTE_HOST + """
ColorBars(width=1280, height=720, pixel_type="YV12").Trim(0, """ + String(BENCH_FRAMES - 1) + """).ShowFrameNumber()
### ###
""")
Prefetch(4)
