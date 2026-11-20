# expect: several ### remote hosts need ### branch
# several hosts are for the branch processes of a branch block
Import(ScriptDir() + "_config.avsi")
LoadPlugin(MPP_DLL)
MP_Pipeline("""
### remote: 127.0.0.1, 127.0.0.2
ColorBars()
### ###
""")
