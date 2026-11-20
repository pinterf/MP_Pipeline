# audio from a local block through a remote block (reverse connection) to the host
# generated settings: MPP_DLL, LOG_DIR, OTHER_PLATFORM, REMOTE_HOST (see run_tests.ps1)
Import(ScriptDir() + "_config.avsi")
LoadPlugin(MPP_DLL)
Import(ScriptDir() + "audio_common.avsi")
Import(ScriptDir() + "remote_common.avsi")
AudioPipeline(AudioImport() + """
AudioSource()
### prefetch: 4, 2
### ###
### remote: """ + RemoteHost() + """
Blur(1.0)
### ###
DelayAudio(0.1)
""")
Assert(HasAudio(last), "audio_remote_second: the output has no audio")
last
