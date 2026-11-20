# a remote branch block: three branch processes started by the agent, non-linear access
# generated settings: MPP_DLL, LOG_DIR, OTHER_PLATFORM, REMOTE_HOST (see run_tests.ps1)
Import(ScriptDir() + "_config.avsi")
LoadPlugin(MPP_DLL)
Import(ScriptDir() + "props_common.avsi")
Import(ScriptDir() + "remote_common.avsi")
MP_Pipeline(PropsImport() + """
### remote: """ + RemoteHost() + """
PropsSource()
### branch: 3, 4
### ###
""")
PropsVerify("remote_branch", "shuffle")
