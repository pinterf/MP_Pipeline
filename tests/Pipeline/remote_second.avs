# a remote block after a local one: the master opens the connection to the agent and hands it
# over to the local block's server (reverse), the remote slave reads the frames and properties
# generated settings: MPP_DLL, LOG_DIR, OTHER_PLATFORM, REMOTE_HOST, REMOTE_HOST2 (see run_tests.ps1)
Import(ScriptDir() + "_config.avsi")
LoadPlugin(MPP_DLL)
Import(ScriptDir() + "props_common.avsi")
Import(ScriptDir() + "remote_common.avsi")
MP_Pipeline(PropsImport() + """
PropsSource()
### prefetch: 4, 0
### ###
### remote: """ + RemoteHost() + """
Invert()
### ###
Invert()
### ###
""")
PropsVerify("remote_second")
