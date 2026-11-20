# a remote first block (### remote, the agent on this machine): frames and properties reach the
# local block and the host over the network transport
# generated settings: MPP_DLL, LOG_DIR, OTHER_PLATFORM, REMOTE_HOST (see run_tests.ps1)
Import(ScriptDir() + "_config.avsi")
LoadPlugin(MPP_DLL)
Import(ScriptDir() + "props_common.avsi")
Import(ScriptDir() + "remote_common.avsi")
MP_Pipeline(PropsImport() + """
### remote: """ + RemoteHost() + """
PropsSource()
### prefetch: 4, 0
### ###
Invert()
### ###
""")
PropsVerify("remote_props")
