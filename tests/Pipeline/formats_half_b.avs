# 16 bit float (half) pixel formats passed from a slave, compared plane by plane with locally made ones
# formats 24..31: planar RGB and RGBA, YUVA 4:2:0, 4:2:2, 4:4:4, 4:4:0, 4:1:1, 4:1:0, all 16 bit float
# generated settings: MPP_DLL, LOG_DIR, OTHER_PLATFORM (see run_tests.ps1)
Import(ScriptDir() + "_config.avsi")
Assert(FunctionExists("IsFloat16"), "SKIP: needs AviSynth+ with the interface V15 16 bit float formats")
LoadPlugin(MPP_DLL)
Import(ScriptDir() + "formats_common.avsi")
FormatsRun(24, "formats_half_b")
