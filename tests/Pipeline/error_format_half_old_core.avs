# expect: needs AviSynth+ interface V15 or later in this process
# a master without the 16 bit float formats receives YUV420PH from a slave of the other bitness (which must have them)
# generated settings: MPP_DLL, LOG_DIR, OTHER_PLATFORM (see run_tests.ps1)
Import(ScriptDir() + "_config.avsi")
Assert(!FunctionExists("IsFloat16"), "SKIP: the master has the 16 bit float formats (runs with an older master core only)")
LoadPlugin(MPP_DLL)
MP_Pipeline("""
### platform: """ + OTHER_PLATFORM + """
ColorBars(width=320, height=240, pixel_type="YUV420P16").ConvertBits(16.0)
### ###
""")
