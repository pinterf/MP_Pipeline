# expect: ### remote: the last script block runs in this process (the host application), it can't be remote
# the last block runs in the host application
Import(ScriptDir() + "_config.avsi")
LoadPlugin(MPP_DLL)
MP_Pipeline("""
ColorBars()
### ###
### remote: 127.0.0.1
Blur(1.0)
""")
