# expect: MP_Pipeline: script block 2: ### remote works in the first block only (for now)
# ### remote in a later block: its upstream would have to serve it over the network (not yet)
Import(ScriptDir() + "_config.avsi")
LoadPlugin(MPP_DLL)
MP_Pipeline("""
ColorBars()
### ###
### remote: 127.0.0.1
Blur(1.0)
### ###
""")
