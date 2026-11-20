# a clip exported by a local block, passed through another local block to a remote block: both
# local servers serve the remote slave (reverse connections), which reads both clips
# generated settings: MPP_DLL, LOG_DIR, OTHER_PLATFORM, REMOTE_HOST, REMOTE_HOST2 (see run_tests.ps1)
Import(ScriptDir() + "_config.avsi")
LoadPlugin(MPP_DLL)
Import(ScriptDir() + "props_common.avsi")
Import(ScriptDir() + "remote_common.avsi")
MP_Pipeline(PropsImport() + """
a = PropsSource()
b = a.Invert()
a
### export clip: b
### ###
Invert()
### pass clip: b
### ###
### remote: """ + RemoteHost() + """
StackHorizontal(Invert(), b)
### ###
""")
PropsVerify("remote_pass")
