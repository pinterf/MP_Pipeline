# a remote block of the other bitness: the agent starts the other bitness pair (on ARM64 / Linux
# "### platform" is ignored there too: a native slave)
# generated settings: MPP_DLL, LOG_DIR, OTHER_PLATFORM, REMOTE_HOST (see run_tests.ps1)
Import(ScriptDir() + "_config.avsi")
LoadPlugin(MPP_DLL)
Import(ScriptDir() + "props_common.avsi")
Import(ScriptDir() + "remote_common.avsi")
MP_Pipeline(PropsImport() + """
### remote: """ + RemoteHost() + """
### platform: """ + OTHER_PLATFORM + """
PropsSource()
### ###
""")
PropsVerify("remote_cross")
