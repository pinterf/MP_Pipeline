"""

Usage example:

"""

LoadPlugin("MP_Pipeline.dll") # can be omitted if put into an autoloaded directory
SetMemoryMax(1) # though avs+ does not allow that low, this allows the lowest possible
MP_Pipeline("""

### platform: win64
# this part of script will be run in a 64 bit process

### dll: avisynth.dll
# you can use a different version of avisynth to run script block, just specify path to the avisynth dll like the line above

BlankClip()
ConvertToYV12()

# The line below is splitter
### ###

### platform: win32

### inherit start ###

# Codes in this block will be copied to all downstream processes (including the main process),
# so you can add LoadPlugin() calls here.

### inherit end ###

ScriptClip("Subtitle(string(current_frame))")
AddGrainC(1.0)


### ###


### platform: win32

a = ColorBars().ConvertToYV12().Subtitle("This is clip A, branch ID = " + string(MP_PIPELINE_BRANCH_ID)) # .ScriptClip("Subtitle(string(current_frame), y=20)")
b = ColorBars().ConvertToYV12().Subtitle("This is clip B, branch ID = " + string(MP_PIPELINE_BRANCH_ID)) # .ScriptClip("Subtitle(string(current_frame), y=20)")

tnlmeans

Subtitle(string(MP_PIPELINE_BRANCH_ID), y=30)


### export clip: a, b
# Export some clip variables to the next downstream process.
# The variables are only available in the next process, unless you add a PASS CLIP statement (see below)

# This part will run parallelly in 4 processes, specified by BRANCH statement below.
### branch: 4, 3

# SOME OTHER FILTERS # <-- Note: Lines after branch statement will be added after SelectEvery

### prefetch: 5, 2
# Prefetch max. 5 frames in this process, 2 frames behind currently requested frame will be kept to allow backward seeking
# All cache frames will be purged if we seek more than 2 frames backward

### ###

StackHorizontal(last, a)

### pass clip: b
# Clip b will also be available in the next process.
# Note that b in the next process is directly imported from the upstream process, that means any changes to this variable
# in current process won't be visible in next process

### prefetch: 5, 2

### ###


StackHorizontal(last, b)

### prefetch: 5, 2

### ###

# Codes here will be run in the main process, all statements (branch, prefetch etc.) in this block will be ignored
last

""")

"""

Note: This example script is used for demonstration only. It is far from optimal. You need to tweak the settings yourself for best speed.

Available statements:

### branch: <number of branch processes>[, <thunk size>]

Parallelize script processing. See example above for details. 

Note that this statement is only suitable for spatial filters. For temporal filters, the processing speed may be slower than single process due to filter mechanics.

Thunking:

You can specify thunk size in the branch statement. For example if you write "### branch: 4, 4", slave processes will process frames like this:

Process 0:  0,  1,  2,  3, 16, 17, 18, 19, ...
Process 1:  4,  5,  6,  7, 20, 21, 22, 23, ...
Process 2:  8,  9, 10, 11, 24, 25, 26, 27, ...
Process 3: 12, 13, 14, 15, 28, 29, 30, 31, ...

If thunk size is set to 1 or omitted, it will behave like using regular SelectEvery and Interleave.

#######################################################

### platform: <win32|win64>

Run the containing part of script on specified platform, so that you can use 32bit filter in 64bit main process, or vice versa.
Only one platform statement is allowed per block (more than one is an error).
Windows x86 / x64 only. On Windows ARM64 and on Linux the statement is ignored: the block runs
in a native slave process, so scripts written for Windows work unchanged.

#######################################################

### prefetch: <max frames in cache per clip>, <frames to keep behind current frame>

Enable prefetching. Please see example above for details.

The process works ahead in the direction of the requests: forward, or backward after two steps back (forward again after two steps forward or a seek). A step back keeps the frames already computed.

Note: Don't enable prefetching in processes that require random access (such as processes that are upstream of branched process) unless you know what you are doing, otherwise performance may be significantly degraded.

#######################################################

### export clip: <one or more clip variables separated by comma>

Please see the example above for details.
A block can export max. 8 clips (besides its result, last).

#######################################################

### pass clip: <one or more clip variables separated by comma>

Please see the example above for details.

#######################################################

### lock threads to cores

Accepted for compatibility and ignored since 2.0: the operating system schedules the threads.
(Before 2.0 the two helper threads of the slave process were locked to logical processors, round
robin over the physical cores. The scheduler handles today's hybrid (P/E core) and many-core
CPUs better.)

#######################################################

### inherit start ### / ### inherit end ###

Duplicate codes into downstream processes.

The code is copied to every downstream process, whatever its platform. When the processes
have different bitness (### platform), don't load plugins from a bitness specific folder here
(LoadPlugin, AddAutoloadDir): 32 and 64 bit dlls cannot be mixed. Put such lines into the
block with the matching ### platform statement instead.

#######################################################

Script name functions in the slave processes

ScriptDir(), ScriptFile() and ScriptName() (and the Utf8 versions) return the same in every
script block as in the main process: the values of the script calling MP_Pipeline (an imported
file's values, when MP_Pipeline is called while that file is imported). So files next to the
script can be found with ScriptDir() in any block. The "SCRIPTDIR" and "MAINSCRIPTDIR" prefixes
of AddAutoloadDir work in the same way.
The current directory of the slave processes is the one of the main process when the slave is
started (usually the script's folder), so relative file names work as well.

#######################################################

### frame props: <on|off>

Default is on: frame properties of the clips leaving the process are passed downstream.
With "off" the frames of this process arrive downstream without any frame property.
Use it when the properties are not needed and passing them is costly (e.g. large
string/data properties), or for comparison when something seems wrong.

#######################################################

### audio: <on|off>

Default is on: the audio of the clips leaving the process is passed downstream.
With "off" the clips of this process arrive downstream without audio (up to 2.0 MP_Pipeline
always removed the audio).

#######################################################

### remote: <host>[:<port>][, <host>[:<port>]...]

In development (after 2.1). Runs the block on another machine, started by the agent running there
(MP_Pipeline.dll.slave.exe --agent, default port 22055); the frames, frame properties and audio
come over TCP. Any block but the last one (that runs in the host application). Several hosts: for
a ### branch block, its processes run on them in turn. host: a name of the [hosts] section of
MP_Pipeline_remote.ini, a host name or an address. The block's paths must be valid on that machine
(UNC paths: \\server\share\...). Setup, security, firewall, antivirus warnings and limits:
README.md, "Remote blocks (network)".

#######################################################

Audio

The audio travels with the clips from block to block, also between win32 and win64, through
branch, prefetch, export clip and pass clip. Every sample type and channel count is passed.
- The GetAudio requests of the host are passed upstream unchanged: every access order works
  (playing, stepping back, seeking). A request larger than the 1 MB audio buffer is split into parts.
- With branch, the audio comes from the first branch process (each branch has the whole audio of
  the clip, only the video frames are distributed).
- A clip without video (audio only) is passed as well.

#######################################################

Pixel formats (AviSynth+)

All AviSynth+ pixel formats can be passed between the processes, also the ones introduced
with interface version 13: YA (Y plus alpha), 4:4:0, and 4:1:1 / 4:1:0 with more than 8 bits
or with alpha. Such a clip needs AviSynth+ with interface version 13 or later in the
receiving process as well, otherwise the script stops with an error message.

The 16 bit float (half) formats of interface version 15 (YUV420PH ... YUVA410PH, YH, YAH,
RGBPH, RGBAPH) are passed too; they need AviSynth+ with interface version 15 or later in the
receiving process.

#######################################################

Frame properties (AviSynth+)

Frame properties travel with the frames between the processes, in both directions of
bitness (win32 <-> win64), through branch, prefetch, export clip and pass clip.

- Requires AviSynth+ with frame property support (interface version 8 or later) in both
  processes. If either side has no frame properties (e.g. AviSynth 2.6), nothing is passed.
- Passed: integer, float and string/data properties, including arrays.
  The binary/UTF-8 type hint of data properties is kept when both cores support it
  (interface version 11 or later).
- Not passed: clip-typed and frame-typed properties. They cannot cross process boundaries
  and are silently skipped.
- Size: up to 4 KB of property data per frame travels together with the frame. Larger
  property sets use an extra shared memory buffer, which grows on demand, shrinks and is
  released again when the large properties are gone (checked every 64 frames of a buffer).
  The limit is 256 MB of property data per frame.

Diagnostics: with the environment variable MPP_TRACE_PROPS=1 set before the host starts,
both sides report the creation, resizing and release of the extra buffers with
OutputDebugString (visible e.g. in DebugView; on Linux on stderr), lines start with "MPP_Props".

See MP_Pipeline_frameprops_demo.avs for an example.

"""

trim(0, 100)


