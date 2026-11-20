# a remote block exports a second clip: the local block reads both from the agent's slave
# generated settings: MPP_DLL, LOG_DIR, OTHER_PLATFORM, REMOTE_HOST (see run_tests.ps1)
Import(ScriptDir() + "_config.avsi")
LoadPlugin(MPP_DLL)
Import(ScriptDir() + "props_common.avsi")
Import(ScriptDir() + "remote_common.avsi")
MP_Pipeline(PropsImport() + """
### remote: """ + RemoteHost() + """
a = PropsSource()
b = a.Invert()
a
### export clip: b
### ###
StackHorizontal(PropsVerify(last, "remote_export"), b)
""")
