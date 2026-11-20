# two remote blocks on two agents: the second agent's slave connects to the first agent (remote
# to remote), then a local block and the host
# generated settings: MPP_DLL, LOG_DIR, OTHER_PLATFORM, REMOTE_HOST, REMOTE_HOST2 (see run_tests.ps1)
Import(ScriptDir() + "_config.avsi")
LoadPlugin(MPP_DLL)
Import(ScriptDir() + "props_common.avsi")
Import(ScriptDir() + "remote_common.avsi")
MP_Pipeline(PropsImport() + """
### remote: """ + RemoteHost() + """
PropsSource()
### ###
### remote: """ + RemoteHost2() + """
Invert()
### ###
Invert()
### ###
""")
PropsVerify("remote_chain")
