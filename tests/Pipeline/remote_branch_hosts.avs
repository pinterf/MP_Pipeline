# a branch block on two agents (### remote with two hosts: the branch processes run on them in
# turn) after a local block: every branch process reads the local server (reverse)
# generated settings: MPP_DLL, LOG_DIR, OTHER_PLATFORM, REMOTE_HOST, REMOTE_HOST2 (see run_tests.ps1)
Import(ScriptDir() + "_config.avsi")
LoadPlugin(MPP_DLL)
Import(ScriptDir() + "props_common.avsi")
Import(ScriptDir() + "remote_common.avsi")
MP_Pipeline(PropsImport() + """
PropsSource()
### ###
### remote: """ + RemoteHost() + ", " + RemoteHost2() + """
Invert()
### branch: 3, 4
### ###
""")
PropsVerify("remote_branch_hosts", "shuffle")
