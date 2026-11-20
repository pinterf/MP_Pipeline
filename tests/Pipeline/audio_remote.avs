# audio from a remote first block (### remote, the agent on this machine)
# generated settings: MPP_DLL, LOG_DIR, OTHER_PLATFORM, REMOTE_HOST (see run_tests.ps1)
Import(ScriptDir() + "_config.avsi")
LoadPlugin(MPP_DLL)
Import(ScriptDir() + "audio_common.avsi")
Import(ScriptDir() + "remote_common.avsi")
AudioPipeline(AudioImport() + """
### remote: """ + RemoteHost() + """
AudioSource()
### prefetch: 4, 2
### ###
Blur(1.0)
### ###
DelayAudio(0.1)
""")
Assert(HasAudio(last), "audio_remote: the output has no audio")
last
