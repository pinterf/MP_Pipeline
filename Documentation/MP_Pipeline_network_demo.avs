# MP_Pipeline network demo (AviSynth+ 3.7 or later, MP_Pipeline 2.2 or later)
#
# Block 2 runs on another machine: the frames go there and back over the network, the frame
# properties set there arrive here too. The main process checks every frame against a local
# copy and shows the result.
#
# Setup, once:
# 1. On the other machine (Windows or Linux, x86, x64 or ARM64, its own AviSynth+), next to its
#    MP_Pipeline plugin, start the agent:
#      Windows: MP_Pipeline.dll.slave.exe --agent --listen 0.0.0.0:22055 --allow 192.168.1.0/24
#      Linux:   libmp_pipeline.so.slave --agent --listen 0.0.0.0:22055 --allow 192.168.1.0/24
#    --allow: the masters' addresses (default: this machine only). Open TCP port 22055 in its
#    firewall; this machine needs no inbound rule (the master opens every connection).
# 2. The same token on both machines: MPP_REMOTE_TOKEN in the environment, or in
#    MP_Pipeline_remote.ini next to the plugin (this machine) and next to the slave (the agent):
#      [security]
#      token = <long random text>
# 3. Set REMOTE below: "address", "address:port", or a name from the [hosts] section of
#    MP_Pipeline_remote.ini.
#
# Through an SSH tunnel instead (the agent listening on 127.0.0.1 of its machine, nothing opened):
#      ssh -N -L 22175:127.0.0.1:22055 user@machine
#    and REMOTE = "127.0.0.1:22175". Every connection goes to the agent's port, so one forwarded
#    port is enough.
#
# Run it on a trusted network only: the agent runs any script its masters send.

REMOTE = "192.168.1.20"

LoadPlugin("MP_Pipeline.dll") # can be omitted if put into an autoloaded directory
MP_Pipeline("""

# Block 1, here: the source, sets a property
ColorBars(width=640, height=360, pixel_type="YV12").Trim(0, 299)
propSet("made_on", "this machine")
### prefetch: 4, 0
### ###

# Block 2, on the other machine: its slave reads block 1 over the network, inverts the frames and
# sets a property per frame (current_frame is set by runtime filters like ScriptClip)
### remote: """ + REMOTE + """
Invert()
ScriptClip(function[](clip c) { c.propSet("remote_frame", current_frame) })
### ###

# Block 3, here again: inverts back, so the frames should equal the source
Invert()
### ###

""")

# Main process: compares every frame with a local copy of the source and shows the properties
# that came back
global DEMO_REF = ColorBars(width=640, height=360, pixel_type="YV12").Trim(0, 299)
ScriptClip(function[](clip c) {
  same = LumaDifference(c, DEMO_REF) == 0.0 && ChromaUDifference(c, DEMO_REF) == 0.0 && ChromaVDifference(c, DEMO_REF) == 0.0
  c.Subtitle("frame " + String(current_frame) + (same ? ": the same as here" : ": DIFFERENT") \
    + "\nremote_frame (set there): " + String(propGetInt(c, "remote_frame")) \
    + "\nmade_on: " + propGetString(c, "made_on"), lsp=10, size=28)
})
