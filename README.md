# MP_Pipeline

MP_Pipeline splits an AviSynth script into blocks that run in separate processes. The frames travel
between the processes through shared memory; the last block of the script runs in the process that
calls MP_Pipeline (the host).

Typical uses:
- Parallel processing: "### branch" runs a block in several processes, "### prefetch" lets a block
  work ahead of the frame requests.
- Mixed bitness: a 32 bit filter in a 64 bit host, or the other way round ("### platform", Windows x86 / x64).
- A different AviSynth version for a block ("### dll").
- Another machine for a block, or for the processes of a branch ("### remote", since 2.2).

Works with AviSynth+ and AviSynth 2.6 (classic). Platforms: Windows x86, x64 and ARM64, Linux x86-64 and aarch64.
Current version: 2.2, see the change log below.

## Contents

- [Installation](#installation)
- [Usage and statements](#usage-and-statements)
- [Frame properties, pixel formats and audio](#frame-properties-pixel-formats-and-audio)
- [Remote blocks (network)](#remote-blocks-network)
- [Building](#building)
- [Tests](#tests)
- [Change log](#change-log)
- [Links and license](#links-and-license)

## Installation

Windows x86 / x64:
- Copy the files of the x86 (or x86_xp) folder to the plugin folder of the 32 bit AviSynth, the files of
  the x64 (or x64_xp) folder to the plugin folder of the 64 bit AviSynth.
- Keep all four files of a folder together: MP_Pipeline.dll and MP_Pipeline.dll.slave.exe, and the pair of
  the other bitness (MP_Pipeline.dll.win64 / .win32 and its .slave.exe), which the "### platform" blocks
  of the other bitness use.
- Mixed bitness needs both the 32 and the 64 bit AviSynth to be installed.
- The _xp builds run on Windows XP as well (Visual C++ v141_xp toolset).
- Runtime of the Visual Studio builds: Microsoft Visual C++ 2015-2022 Redistributable, 14.44 or newer
  (on Windows 7: 14.44.35211, the last version installing there, the same as AviSynth+ needs). The _xp
  builds need the last XP compatible one on XP, 14.27.29114 (14.28.29213 was reported to work too).

Windows on ARM64: MP_Pipeline.dll and MP_Pipeline.dll.slave.exe of the ARM64 build (llvm-mingw, built
by build_arm64_mingw.bat) next to each other in the plugin folder of the ARM64 AviSynth+. There is no
other bitness pair, "### platform:" is ignored.

Linux: libmp_pipeline.so and libmp_pipeline.so.slave next to each other in the AviSynth+ plugin folder
(cmake --install puts them into lib/avisynth), see Building.

## Usage and statements

```
LoadPlugin("MP_Pipeline.dll")  # not needed in an autoload folder
MP_Pipeline("""
ColorBars().ConvertToYV12().Trim(0, 999)
### prefetch: 5, 2
### ###
Blur(1.0)
""")
```

The line "### ###" ends a block. Every block but the last runs in its own slave process, the last one
runs in the host. A block starts with the last clip of the previous one (`last`); other clips are
handed over with "### export clip" and "### pass clip".

| Statement | What it does |
| --- | --- |
| `### ###` | Ends a block (the splitter line). |
| `### branch: n[, thunk size]` | Runs the block in n processes, each one produces a share of the frames. For spatial filters. |
| `### prefetch: max frames, frames behind` | The block works ahead of the requests, caching up to max frames: forward, or backward after two steps back. |
| `### export clip: a, b` | Makes clip variables (max. 8) of the block available in the next block. |
| `### pass clip: a` | Passes a clip received from upstream on: it is available in the next block as well. |
| `### platform: win32\|win64` | Runs the block in a slave of that bitness. Windows x86 / x64 only, ignored on ARM64 and Linux (a native slave). |
| `### dll: path` | The avisynth.dll (libavisynth.so) the block runs with. |
| `### remote: host[:port][, host...]` | Runs the block on another machine, through the agent running there; several hosts: the processes of a branch block on them in turn (see below). |
| `### inherit start ###` ... `### inherit end ###` | Copies the lines between them into all downstream blocks, e.g. LoadPlugin calls. |
| `### frame props: on\|off` | Passes the frame properties downstream or not (default: on). |
| `### audio: on\|off` | Passes the audio downstream or not (default: on). |
| `### setmtmode: a, b` | SetMTMode(a, b) in the block (AviSynth 2.6 classic MT). |
| `### lock threads to cores` | Accepted and ignored since 2.0. |

Every statement is described, with a full example script, in Documentation/MP_Pipeline_readme_avsplus.avs
(and MP_Pipeline_readme_avs26.avs for AviSynth 2.6).

## Frame properties, pixel formats and audio

With AviSynth+ the frame properties travel with the frames (also between win32 and win64), and all pixel
formats can be passed, including YA, 4:4:0, and 4:1:1 / 4:1:0 of interface V13 and the 16 bit float
(half) formats of interface V15 (YUV420PH ... YH, YAH, RGBPH). The audio is passed
too, in any sample type and channel count. The requirements and the limits are in the documentation
script mentioned above; Documentation/MP_Pipeline_frameprops_demo.avs and
MP_Pipeline_audio_demo.avs are examples.

## Remote blocks (network)

Since 2.2. `### remote: host[:port]` runs a block on another machine: the agent
there starts its slave, the frames, frame properties and audio come over TCP. Any block can be
remote except the last one (it runs in the host application). With `### branch` every branch
process runs on that machine; with several hosts (`### remote: render1, render2`) the branch
processes run on them in turn. `### platform` and `### dll` apply there.
Documentation/MP_Pipeline_network_demo.avs is a complete example with the setup steps: a block on
the other machine, every frame checked against a local copy.

```
MP_Pipeline("""
### remote: render1
LWLibavVideoSource("\\fileserver\video\movie.mkv")
HeavyDenoise()
### ###
Sharpen(0.3)
""")
```

On the other machine, start the agent (the slave executable of the plugin folder):

```
MP_Pipeline.dll.slave.exe --agent [--listen address:port] [--allow list] [--config file] [--max-sessions n]
```

Settings: MP_Pipeline_remote.ini next to the plugin (the master) and next to the slave executable
(the agent); the command line overrides the agent's. MPP_REMOTE_TOKEN overrides the token.

```
[hosts]                      ; the master: names for ### remote
render1 = 192.168.1.20:22055
[security]
token = <long random text, the same on every machine>
[agent]                      ; the agent
listen = 0.0.0.0:22055
allow = 192.168.1.0/24       ; default: this machine only (127.0.0.1, ::1)
max_sessions = 4
```

- One port (default 22055), on the agent's machine only: the master opens every connection and
  needs no inbound rule. See [Firewall](#firewall).
- The block's script runs on the agent's machine: its paths must be valid there. Use UNC paths
  (`\\server\share\...`): an agent running elevated or as a service does not see the user's
  mapped drives. Plugins: those of that machine (autoload, or LoadPlugin paths valid there).
- Security: the agent runs any script its masters send, and a script can load any DLL. Run it on
  a trusted network only, never reachable from the internet, as a normal user. Every connection is
  authenticated with a challenge / response (HMAC-SHA256): the token never crosses the network;
  the data is not encrypted.
- When the master ends, crashes or goes silent for 10 s, the agent ends its slaves.
- Frames are sent uncompressed: 1080p YV12 is about 35 fps on 1 GbE. Worth it for slow, heavy
  blocks.
- Read-ahead: the reading side asks for the next frames before they are needed, so the network's
  round trip does not add up per frame. See [Read-ahead](#read-ahead).
- How the blocks connect (the master never listens, only the agents do):
  - remote block -> a block on this machine: the reading process connects to the agent;
  - a block on this machine -> remote block: the master connects to the agent and hands the
    connection over to the local block. A local block whose clips a remote block reads (the next
    block, or an exported clip passed on) serves all its readers over TCP, the local ones on
    127.0.0.1;
  - remote block -> remote block on another machine: that machine connects to the first one's
    agent. So the first agent has to allow it (`allow`), and the host given in `### remote` must
    be reachable from there too (not 127.0.0.1). The same machine: it connects to its own agent.
- The clips of a local block cross the network once per remote process reading them; a branch
  block over several hosts gets all its input over the network.
- MPP_TRANSPORT=tcp (environment) runs every local hop over TCP on 127.0.0.1 too: a test of the
  network code on one machine.

### Read-ahead

Without read-ahead each frame costs a full round trip: the request goes out, the server works,
the frame comes back, and only then goes the next request. The server answers the requests of a
connection in order, so the reading side (MPP_NetClient) sends the requests of the frames it
expects next without waiting for the answers. The server then works on them while a frame is on
its way and while the host works on it.

Which frames come next is guessed from the access pattern, with the pattern lock of the
AviSynth+ Prefetcher (Prefetcher.cpp): the step between two requests has to repeat three times
to lock (forward, backward, every n-th frame), and three misses unlock or move it to a new step.
The Prefetcher reads ahead with spare threads; here a frame read ahead in vain holds up the next
real request on the connection, so the rules are stricter:

- No pattern locked, nothing read ahead (the Prefetcher reads the next frames then too).
- The depth grows with the run of requests that fit the pattern (half of it, up to the setting)
  and starts again after a jump: a short run after a seek wastes few frames.
- A request of a frame already read ahead, or just beyond them, keeps the lock; one a little
  behind (out of order, a step back) is no jump. Six requests covering six consecutive frames lock
  too, in any order: the threads of a multithreaded host ask for frames out of order (1, 0, 3, 2,
  5, 4 never repeats a step).
- The last 64 frames delivered are never read ahead (an out-of-order host asked for them already).
- A frame read ahead that fails on the server reports its error only if it is asked for.

MPP_NET_READ_AHEAD (environment of the reading process: the host, or the agent for its slaves)
sets the frames read ahead per clip at most: default 4, 0: off; fewer for large frames (256 MB
per reader at most).

Measured with tests/NetBench/bench_net.sh on Linux (simulated networks: netem on the loopback
device), 240 frames 1280x720 YV12 (a frame takes about 11 ms at 1 Gbit/s), read-ahead 4 against
off. wan: 10 ms round trip, 1 Gbit/s; lan: 0.2 ms round trip, 1 Gbit/s; loopback: no delay or
limit. The frames were the same in every run.

Without read-ahead a frame costs the round trip + the transfer + the block's work (it works one
frame ahead by default) + the host's work, one after the other; with read-ahead they overlap, and
a frame costs about the slowest of them. So the gain depends on how the work per frame compares
with the network.

Little work per frame (about 2 ms on the agent, 1-2 ms in the host): the network is the limit.

| access pattern | wan | lan | loopback |
|---|---|---|---|
| forward, backward, every 2nd frame | 2.0-2.2x | 1.15-1.36x | 1.3-1.7x |
| scrub (a seek, 24 frames forward), step back (30 forward, 10 back), out of order | 1.5-2.0x | 1.04-1.29x | 1.2-1.75x |
| random | 1.00x | 1.00x | 1.00x |
| multithreaded host (Prefetch(4) after the pipeline), all patterns | 1.0-2.0x | 0.98-1.22x | 0.93-1.29x |

The scenarios: one hop (the source block remote), two hops (a local source, a remote filter, the
host: the frames cross twice), a remote filter (eight Blur), and the multithreaded host.

The work per frame on the agent (one hop, forward / backward):

| work per frame | wan | lan | loopback |
|---|---|---|---|
| about 2 ms | 2.06x / 2.04x | 1.24x / 1.23x | 1.38x / 1.36x |
| about 10 ms | 2.63x / 2.59x | 1.94x / 1.93x | 1.14x / 1.08x |
| about 41 ms | 1.62x / 1.57x | 1.30x / 1.28x | 1.30x / 1.10x |
| about 41 ms, `### prefetch: 4, 0` (*) | 1.14x / 1.87x | 1.21x / 1.92x | 0.99x / 1.97x |

- The most is gained when the work is about as long as the round trip and the transfer: they then
  hide each other (10 ms: 2.6x with a 10 ms round trip, 1.9x on the LAN, where the transfer is
  most of the network's time).
- A slow block is the limit itself: forward reading gains little once the block works ahead on
  its own (`### prefetch`).
- (*) Measured before `### prefetch` learned to work ahead backward (see the change log): it
  worked ahead forward only then, and without read-ahead backward reading took 82 ms per frame
  instead of 41 (the block computed frames nobody asked for, then the requested ones). Backward
  reading without read-ahead is faster now, so the read-ahead gains less there than this row says.

### Firewall

The agent's machine needs one inbound rule, for the agent's port. The master's machine needs none.
The plugin itself never listens on the network: with MPP_TRANSPORT=tcp it listens on 127.0.0.1 only,
which no firewall asks about. Both the firewall and the agent's allow list have to let a master in.

Windows (Vista and newer):

- The first time the agent listens on a network address (not 127.0.0.1), Windows Defender Firewall
  asks whether to allow "SplitProcess_Slave MP_Pipeline helper" on private and public networks.
  Allowing needs administrator rights.
- Cancelling the prompt is not neutral: Windows then adds inbound *block* rules for the program, and
  a block rule wins over every allow rule, also over a port rule added later. When the master gets
  a timeout although the port rule is there, look for a block rule of MP_Pipeline.dll.slave.exe in
  wf.msc, Inbound Rules, and delete it.
- The prompt's rules belong to the executable's path: a moved plugin folder, or a new release
  unpacked elsewhere, asks again. A port rule does not depend on the path:

  ```
  netsh advfirewall firewall add rule name="MP_Pipeline agent" dir=in action=allow protocol=TCP localport=22055 remoteip=192.168.1.0/24
  ```

  `remoteip=localsubnet` works too. Without `profile=` the rule applies to private and public
  networks alike.

Windows XP (SP2, SP3), in place of the netsh line above:

```
netsh firewall add portopening protocol=TCP port=22055 name="MP_Pipeline agent" mode=ENABLE scope=CUSTOM addresses=192.168.1.0/255.255.255.0
```

Linux:

```
sudo ufw allow from 192.168.1.0/24 to any port 22055 proto tcp
sudo firewall-cmd --permanent --add-rich-rule='rule family="ipv4" source address="192.168.1.0/24" port port="22055" protocol="tcp" accept' && sudo firewall-cmd --reload
```

Security suites that also control outgoing connections may ask on the master's machine. There
the connections are opened by the host application (VirtualDub2, AvsPmod, ffmpeg, an encoder), and
by MP_Pipeline.dll.slave.exe for the blocks running in slaves on this machine.

### Antivirus and SmartScreen

Since 2.2 the slave executable can do what remote access tools do: listen on a port, receive a
script over the network and run it, start processes and hand sockets over to them. It is not
signed. Heuristic and behaviour based engines may flag or quarantine it, e.g. as a generic or
"potentially unwanted" detection, most likely when the agent starts listening. The same file is
the local slave, so a quarantined slave breaks every MP_Pipeline script, not only the remote ones
(the slave can't be started).

- Get the release from the project's GitHub release page only.
- When a file is quarantined: report it to the vendor as a false positive (Microsoft:
  https://www.microsoft.com/wdsi/filesubmission), restore it, and if needed exclude that file or the
  plugin folder. An exclusion is a trust decision: make it only for a copy from the release page.
- SmartScreen ("Windows protected your PC") can appear when a downloaded executable is started from
  Explorer. Properties, Unblock (or PowerShell `Unblock-File`) removes the download mark. The plugin
  starts its slaves itself, SmartScreen does not check those starts.
- With Smart App Control on (Windows 11), unsigned programs and plugins are blocked altogether: this
  hits AviSynth plugins in general, not only MP_Pipeline.

The engines are not entirely wrong about the capability: the agent runs the scripts it is sent. Set
a long token, keep the allow list narrow, keep the port closed to the internet, run the agent as a
normal user, and stop it when it is not needed.

### History: TCPDeliver

AviSynth 2.5 had a network transport: TCPDeliver by Klaus Post (2004). `TCPServer(clip, port)`
served a clip (default port 22050), `TCPSource(host, port, compression)` fetched its frames and
audio in another AviSynth instance, on the same or another machine. It is not part of AviSynth+
(only its documentation page is still there).

MP_Pipeline 0.2 and 0.3 (2011) used a patched TCPDeliver as the transport between their local
processes: several clips per server, a thread-safe server. Shared memory replaced it in 2012. What
is left of it is the design: frame prefetching (`max_cache_frames`, `cache_behind`) started in the
patched TCPServer, and the requests of the shared memory transport (video info, frame, parity,
audio) are TCPDeliver's. `### remote` uses no code of it.

| | TCPDeliver | `### remote` |
| --- | --- | --- |
| Remote side | Started by hand: a script with TCPServer, open in an application on that machine | Started by the agent: the master sends the block's script, the agent starts the slaves |
| Who connects | The client connects to the server | The master opens every connection, the master's machine needs no inbound rule |
| Ports | One per server (default 22050) | One for the agent (default 22055), each connection is handed over to its slave |
| Authentication | None (anyone reaching the port could read the clip, but not run anything) | Challenge / response, HMAC-SHA256 with a shared token; address allow list |
| Lifetime | As long as the server's application is open | The agent ends the slaves when the master ends, crashes or is silent for 10 s |
| Compression | None, or delta + LZO, Huffman, GZip, RLE | None for now (the frame message has room for it) |
| Formats | AviSynth 2.5: YV12, YUY2, RGB, audio | Every AviSynth+ format, frame properties, audio |
| Platforms | Windows | Windows (XP to 11, x86, x64, ARM64), Linux |
| Clients | Several clients per server | One master per session, several sessions per agent |
| Encryption | None | None |

## Building

- Visual Studio: AVS_SplitProcess.sln. Release (x86, x64): Visual Studio 2026 (v143 toolset);
  ReleaseXP: Visual Studio 2022 (v141_xp toolset, VS 2026 has none).
  The Visual Studio build copies the files of the other bitness pair to the other platform's Output folder.
- CMake (MinGW GCC / Clang, llvm-mingw): CMakeLists.txt, e.g. in an MSYS2 MinGW shell
    cmake -B build -S . -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build
  The C++ runtime is linked statically. MSVC uses the solution.
  A MinGW build works with a MinGW built AviSynth+ only (C++ exceptions of the AviSynth interface).
- Windows on ARM64: build_arm64_mingw.bat, cross-compiled on x64 Windows with llvm-mingw
  (https://github.com/mstorsjo/llvm-mingw, UCRT flavour; set LLVM_MINGW_ROOT), CMake and Ninja.
  Output: out\ARM64\llvm-mingw. The toolchain file is cmake/toolchains/llvm-mingw-aarch64.cmake.
- Linux (GCC, Clang): the same CMakeLists.txt
    cmake -B build -S . -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build && sudo cmake --install build
  Output: libmp_pipeline.so and libmp_pipeline.so.slave, installed together into lib/avisynth (the
  slave must be next to the plugin). "### dll:" takes a libavisynth.so path. Tested on Ubuntu 26.04
  (GCC 15, Clang 21, AviSynth+ 3.7.6), Ubuntu 22.04 (GCC 13, AviSynth+ 3.7.5) and Raspberry Pi OS on a
  Raspberry Pi 5 (aarch64, GCC 14, AviSynth+ with interface V15).

## Tests

- tests/Pipeline/run_tests.ps1: pipeline tests on Windows (AVSMeter based; the audio scenarios run with
  the avs_run test host, built by build_avs_run.bat).
- tests/Pipeline/run_tests.sh: the same on Linux, with the avs_run test host (cmake -DMPP_BUILD_TESTS=ON).
- Both start two test agents on 127.0.0.1 for the remote_*.avs scenarios; -Transport tcp
  (Windows) / MPP_TRANSPORT=tcp (Linux) runs every scenario with the network transport.
- tests/NetBench/bench_net.sh: speed tests of the network read-ahead on Linux, on simulated
  networks (netem in a private network namespace, no root): every scenario with several access
  patterns (avs_run -access), read-ahead off and on, the frames compared.
  tests/NetBench/bench_net.ps1: the same on Windows, loopback only, for comparing AviSynth+ builds
  in the host process (-Variants "name=AviSynth.dll;VAR=value").
- tests/FrameProps: serializer unit test.
See the comments in the files.

## Change log

In short (2.0 to 2.2):
  - Network option: script blocks on other machines ("### remote"), run by an agent there (2.2)
  - Audio is passed between the processes (2.1)
  - Frame properties are passed between the processes
  - AviSynth+ interface V13 pixel formats: YA, 4:4:0, 4:1:1 / 4:1:0; V15 16 bit float (half) formats (2.2)
  - Portable source, no longer tied to MSVC: builds with MSVC, ClangCL, GCC and Clang (MinGW, llvm-mingw)
  - CMake build (CMakeLists.txt) next to the Visual Studio solution: MinGW, llvm-mingw and Linux
  - Windows on ARM64 (aarch64) build
  - Linux support: x86-64, and aarch64 (Raspberry Pi 5) since 2.2
  - Many stability fixes and clearer error messages

2.2 (20261211) pinterf
* Network option: a script block on another machine ("### remote: host[:port]", any block but the
  last), run by the agent there (MP_Pipeline.dll.slave.exe --agent, one port, default 22055); a
  branch block over several hosts ("### remote: host1, host2"). The master never listens: it opens
  the connections to the agents also for the remote blocks reading local ones.
  Connections are authenticated (challenge / response, HMAC-SHA256, shared token in
  MP_Pipeline_remote.ini or MPP_REMOTE_TOKEN); the agent has an address allow list (default: this
  machine only) and ends a session's slaves when its master ends or goes silent.
* Network transport: MPP_NetServer / MPP_NetClient. The agent hands each connection over to the
  slave (Windows: WSADuplicateSocket, also on XP; Linux: SCM_RIGHTS through the slave's stdin,
  now a Unix socket pair). MPP_TRANSPORT=tcp runs every local hop over TCP (tests).
* Network read-ahead: MPP_NetClient detects the access pattern (the AviSynth+ Prefetcher's pattern
  lock, adapted: nothing read ahead without a pattern, the depth grows with the run, frames out
  of order lock too) and sends the next requests before the answers come (MPP_NET_READ_AHEAD).
* "### prefetch" works ahead in the direction of the requests: backward after two steps back
  (forward again after two steps forward or a seek), and a step back keeps the frames already
  computed. Before, every step back cleared the block's cache, and the block then computed the
  frames after it again, which the next step back had to wait for: stepping back through a slow
  block (30 frames forward, 10 back) is 1.45x faster with shared memory, 1.48x over TCP.
* avisynth.h of AviSynth+ interface V15. The 16 bit float (half) formats (YUV420PH ... YUVA410PH, YH,
  YAH, RGBPH, RGBAPH) are passed between the processes. Such a clip needs AviSynth+ with interface
  V15 or later in the receiving process too, otherwise a clear error says so.
* Fix (Windows XP): a slave could hang at the start (its reader of the master's messages blocked the
  initialization of avisynth.dll); the agent did not start with its default allow list (XP without
  IPv6 could not parse ::1). Tested on Windows XP SP3 (32 bit).
* Linux aarch64: builds natively and passes the tests, on a Raspberry Pi 5 (Raspberry Pi OS, GCC 14,
  AviSynth+ with interface V15: the 16 bit float formats too); also as the remote machine of a
  Windows x64 master.
* Documentation: remote blocks, read-ahead, firewall and antivirus notes; new demo script
  Documentation/MP_Pipeline_network_demo.avs (with the agent setup).
* Tests: remote_*.avs and audio_remote*.avs with two test agents; run_tests.ps1 -Transport tcp;
  tests/NetBench (speed); avs_run -access / -hash; formats_half_a/b.avs and
  error_format_half_old_core.avs (16 bit float).

2.1 (20261119) pinterf
* Audio is passed between the processes (up to 2.0 it was removed): every sample type and channel
  count, also between win32 and win64, with branch (the audio of the first branch process), prefetch,
  export clip and pass clip. The GetAudio requests of the host are passed upstream unchanged, in any
  order (playing, stepping back, seeking); a request larger than the 1 MB audio buffer is split into parts.
  A clip without video (audio only) is passed as well.
* New statement: ### audio: on|off (default: on). "off" passes the clips of the block downstream
  without audio. (new MPP_SharedMemoryServer parameter: audio)
* The shared memory layout changed: MP_Pipeline.dll, its .slave.exe and the other bitness pair must
  be from the same version (a mismatch is reported).
* Tests: audio scenarios (tests/Pipeline/audio_*.avs) with the avs_run test host, on Windows too
  (build_avs_run.bat). The audio is read frame by frame, in large requests, stepping back and with
  random seeks, and compared with the same script run without MP_Pipeline.
* Documentation: audio; new demo script Documentation/MP_Pipeline_audio_demo.avs.
  MP_Pipeline_readme_avs26.avs: "### lock threads to cores" is accepted and ignored since 2.0.
* Build: NOMINMAX before the Windows headers (no min / max macros).
* Build: build_release.bat builds the x86 / x64 Release with the v143 toolset again (the 2.0 package
  was built with v145): it runs with the VC++ 14.44 runtime, the last one for Windows 7.

2.0 (20261118) pinterf
* Frame properties are passed between the processes (AviSynth+, interface V8 or later on both sides),
  also between win32 and win64, with branch, prefetch, export clip and pass clip.
  Integer, float and data properties incl. arrays; the data type hint (binary/UTF-8) is kept when both
  sides have interface V11 or later. Clip and frame typed properties are skipped.
  Up to 4 KB of property data per frame travels with the frame, larger property sets use an extra
  shared memory buffer per frame slot (grows, shrinks and is released on demand), max. 256 MB per frame.
  MPP_TRACE_PROPS=1 environment variable: reports the extra buffer events with OutputDebugString
  (on Linux to stderr).
* New statement: ### frame props: on|off
  "off" passes the frames of the block without frame properties (default: on).
  (new MPP_SharedMemoryServer parameter: props)
* Support the pixel formats of AviSynth+ interface V13: YA (Y plus alpha), 4:4:0, and 4:1:1 / 4:1:0
  with more than 8 bits or with alpha. YA clips could not be passed before.
  Such a clip needs AviSynth+ with interface V13 or later in the receiving process too, otherwise a
  clear error message is shown.
* ScriptDir(), ScriptFile(), ScriptName() and their Utf8 versions work in the slave processes too,
  returning the values of the script calling MP_Pipeline (they were undefined in the slaves).
  Also the SCRIPTDIR / MAINSCRIPTDIR prefixes of AddAutoloadDir.
* Fix: empty "Unable to create slave process. Message:" when the slave failed after printing other
  output (e.g. LSMash indexing progress), or when it exited without a message. The slave's last error
  message is shown now, or its exit code.
* Clear error messages instead of "Invalid arguments to function 'MPP_PrepareDownstreamClip'":
  "script block N must end with a clip" and "script block N: exported variable 'x' is not a clip"
* Exporting more than 8 clips from a block: the error message tells the block number and the count
  ("script block N exports X clips, max. 8 are allowed"), it is checked before any slave starts
* Fix: a slave killed or crashed while running no longer hangs the master and the other slaves: the
  waiting side notices the lost process within about 0.3 s, and the error "The upstream slave process
  ended unexpectedly." reaches the host; every slave ends and the shared memory is removed
* More than one "### platform" statement in a block is an error (the first one was used silently)
* AviSynth+ headers updated to interface V14
* Build: Visual Studio 2026 (v143 toolset) for x86 / x64; the XP builds (ReleaseXP, v141_xp toolset) need
  Visual Studio 2022, VS 2026 has no v141_xp toolset. Fix: building the solution in ReleaseXP
  configuration built the Release (non-XP) projects.
* Build: the filter definition generator runs with the Python launcher (py -3)
* Source: standard C++ instead of MSVC-only constructs (__try/__finally, temporaries bound to non-const
  references, __declspec(align)); builds with ClangCL as well, compiles with MinGW GCC and llvm-mingw
  (x86, x64, aarch64). The shared memory layout is the same with every compiler (compile-time checks).
* Build: no external libraries. The asmlib memory/string functions (lib/alibcof*.lib) are replaced by
  the standard ones; the unused AviSynth import
  libraries and the lib folder are removed. Links only system libraries (rpcrt4, psapi).
* Source: synchronization with standard C++ (std::atomic, std::mutex) instead of the Interlocked
  functions, volatile and critical sections. The spin locks in the shared memory take and release
  with acquire / release ordering: correct with every compiler and CPU (the old volatile store
  relied on MSVC's x86/x64 behavior, a prerequisite for ARM64). The shared memory layout is unchanged.
* "### lock threads to cores" is accepted and ignored: no more thread pinning, the operating system
  schedules the threads (better suited to today's hybrid and many-core CPUs).
  The fetcher_thread_lock_to_cpu / server_thread_lock_to_cpu parameters of MPP_SharedMemoryServer
  are ignored as well.
* Linux support (x86-64, GCC and Clang, AviSynth+ 3.7.5 and 3.7.6): the platform layer has a POSIX
  implementation (shared memory with shm_open, process-shared robust pthread events, posix_spawn, the
  slave ends with the master); libmp_pipeline.so with libmp_pipeline.so.slave next to it.
  "### platform:" is Windows x86 / x64 only, ignored on Linux (a native slave: scripts run unchanged).
  Tests: tests/Pipeline/run_tests.sh with the avs_run test host.
* Build: CMake build for MinGW (GCC, Clang) and llvm-mingw. A MinGW build needs a MinGW built
  AviSynth+ in its process (the C++ exceptions of the AviSynth interface differ between MSVC and
  MinGW), the MSVC builds an MSVC built one.
* Windows on ARM64 build (build_arm64_mingw.bat, cross-compiled with llvm-mingw) for the llvm-mingw
  built ARM64 AviSynth+. "### platform:" is ignored there (a native slave). Tested on Windows 11 ARM64
  with AviSynth+ 3.7.6.
* Documentation: frame properties, pixel formats, ### frame props statement;
  new demo script Documentation/MP_Pipeline_frameprops_demo.avs
* Tests: tests/Pipeline (AVSMeter based pipeline tests, run_tests.ps1) and tests/FrameProps
  (frame property serializer unit test)
* Development of this release was assisted / co-authored by Claude Code (Anthropic) and occasionally
  other AIs: code, tests and documentation, based on pinterf's ideas, organization and former test
  scripts, directed and reviewed by pinterf.

0.23 (20211008) pinterf
* Adapt to post-3.7.1test17 arrays: named arrays are undefined if they are not given like any other named parameter type.
  Code was explicitely checked for array-ness.
  (case of MPP_SharedMemoryServer  [aux_clips]c*, because Avisynth differs between an explicite zero sized array parameter
   and a not-given parameter. Internally generated MPP script does not pass the parameter by default)

0.22 (20201115) pinterf
* Fix crash when there were too many characters (over some hundred) in script between
  inherit start and inherit end markers (regex library limitation)

0.21 (20200605) pinterf
* Fix buffer overflow for alpha-aware YUVA420 and YUVA422
* Fix passing packed RGB formats

0.20 (20200404) pinterf
* Avisynth+ support
  Add version resource
  Build: move to VS2019, v142 and v141_xp toolset
  Cleanup folder structure

0.18.2: (20190114) realfinder
* Avisynth 2.6 Classic MT support (realfinder). ### setmtmode: a, b Translates into SetMTMode(a,b)

0.18
* Fix deadlock when exported clip is consumed by multiple script block

0.17
* Properly terminate slave processes when initialization fails
* Fix "Not a clip" error when using ### inherit and the last block is empty

0.16
* Try to silent all error dialogs on exit of slave process
* Slave process shouldn't be stuck on exit anymore, it will terminate itself if it doesn't exit cleanly after 15 seconds
* Fix ### branch statement, previously it incorrectly rejects some input

0.15
* Properly clean script environment up on exit
* Allow using different avisynth dll to run script block (### dll)

0.14
* Fixed another crashing bug

0.13
* Fixed a bug that causes occasional crashing

0.12
* Fixed a problem that makes scripts unable to be loaded in some programs

0.11
* Greatly improved performance, maximum 80% overhead reduction
* New feature: Ability to lock threads to cores, may improve performance in some cases
* (0.10 is skipped to avoid confusion)

0.9
* New feature: Frame prefetching
* New feature: Exporting multiple clip variables in a single process
* New feature: Code block can be shared between processes

0.3
* Binaries in the x86 folder are in correct version now (In 0.2 the win64 slave is actually win32...)
* Integrated a patched TCPDeliver, no longer depend on the external one
* Fixed random crash when filter chain is destroyed
* Thunked branching

0.2
* x64 support (please copy TCPDeliver.dll in the package to respective plugin folder)
* x86/x64 mixed slave process (requires both x86/x64 version of AviSynth to be installed)
* Add a script variable in branch slave process, make it distinguishable in script

## Links and license

- Forum: https://forum.doom9.org/showthread.php?t=163281 and
  http://www.nmm-hd.org/newbbs/viewtopic.php?f=7&t=498
- AviSynth wiki: http://avisynth.nl/index.php/MP_Pipeline
- Original source code: https://github.com/SAPikachu/MP_Pipeline
- This version: https://github.com/pinterf/MP_Pipeline

Copyleft 2011-2012 SAPikachu (sapikachu@gmail.com, http://www.sapikachu.net)
Additional work 2018 realfinder, 2020-21, 2026 by pinterf
Licensed under GPL (http://www.gnu.org/copyleft/gpl.html).
