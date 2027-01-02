#!/usr/bin/env python

# Automated script to run the pspautotests test suite in PPSSPP.

import sys
import os
import subprocess
import random
import threading
import glob
import platform
import re
import socket


PPSSPP_EXECUTABLES = [
  # Windows. The machine's own architecture comes first: an x64 build runs on Windows-on-ARM too,
  # under emulation, so looking for it first would quietly test the emulated build instead.
  "Windows\\Debug\\PPSSPPHeadless.exe",
  "Windows\\Release\\PPSSPPHeadless.exe",
] + ([
  "Windows\\ARM64\\Debug\\PPSSPPHeadless.exe",
  "Windows\\ARM64\\Release\\PPSSPPHeadless.exe",
] if platform.machine().lower() in ("arm64", "aarch64") else []) + [
  "Windows\\x64\\Debug\\PPSSPPHeadless.exe",
  "Windows\\x64\\Release\\PPSSPPHeadless.exe",
  "build*/PPSSPPHeadless.exe",
  "./PPSSPPHeadless.exe",
  # Mac
  "build*/Debug/PPSSPPHeadless",
  "build*/Release/PPSSPPHeadless",
  "build*/RelWithDebInfo/PPSSPPHeadless",
  "build*/MinSizeRel/PPSSPPHeadless",
  # Linux
  "build*/PPSSPPHeadless",
  "./PPSSPPHeadless",
  # CI
  "ppsspp/PPSSPPHeadless",
  "ppsspp\\PPSSPPHeadless.exe",
]

PPSSPP_EXE = None
TEST_ROOT = "pspautotests/tests/"
TIMEOUT = 5

# The slower CPU backends need a longer wall clock on the CPU-heavy tests - the interpreter runs
# misc/deadbeef in about 3s. Scale the timeout per backend rather than raising it for everyone, so
# a genuine hang under the JIT is still caught in five seconds.
CPU_TIMEOUTS = {
  'interpreter': 20,
  'ir': 10,
  'jit': 5,
  'jit-ir': 5,
}

DEBUG_TIMEOUT_SCALE = 3

class Command(object):
  def __init__(self, cmd, data = None):
    self.cmd = cmd
    self.data = data
    self.process = None
    self.output = None
    self.timeout = False

  def run(self, timeout):
    def target():
      self.process = subprocess.Popen(self.cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
      if self.data is not None:
        self.process.stdin.write(self.data.encode('utf-8'))
      self.process.stdin.close()
      # Passed on as it comes, and kept, so the failures can be listed again at the end.
      self.output = []
      for line in iter(self.process.stdout.readline, b''):
        sys.stdout.buffer.write(line)
        sys.stdout.flush()
        self.output.append(line.decode('utf-8', errors='replace').rstrip('\r\n'))
      self.process.wait()

    thread = threading.Thread(target=target)
    thread.start()

    thread.join(timeout)
    if thread.is_alive():
      self.timeout = True
      if sys.version_info < (2, 6):
        os.kill(self.process.pid, signal.SIGKILL)
      else:
        self.process.terminate()
      thread.join()

    return self.process.returncode

# Test names are the C files without the .c extension.
# These have worked and should keep working always - regression tests.
# -g flag runs these.
tests_good = [
  "cpu/cop0/eret",
  "cpu/cpu_alu/cpu_alu",
  "cpu/cpu_alu/cpu_branch",
  "cpu/cpu_alu/branch_link_ra",
  "cpu/cpu_alu/cpu_branch2",
  "cpu/cpu_alu/cpu_div",
  "cpu/cpu_alu/shift_encodings",
  "cpu/cpu_alu/allegrex_encodings",
  "cpu/jump/unaligned",
  "cpu/delayslot/branch",
  "cpu/vfpu/callout",
  "cpu/vfpu/colors",
  "cpu/vfpu/convert",
  "cpu/vfpu/convert_scaled",
  "cpu/vfpu/minmax",
  "cpu/vfpu/minmax_zero",
  "cpu/vfpu/minmax_tie",
  "cpu/vfpu/prefix_branch",
  "cpu/vfpu/prefix_ctrl",
  "cpu/vfpu/prefix_lanes",
  "cpu/vfpu/prefix_load",
  "cpu/vfpu/vfim",
  "cpu/vfpu/vbranch",
  "cpu/vfpu/vrnd",
  "cpu/vfpu/overlap",
  "cpu/vfpu/gum",
  "cpu/vfpu/matrix",
  "cpu/vfpu/vavg",
  "cpu/vfpu/exact",
  "cpu/vfpu/signed_zero",
  "cpu/vfpu/vrot",
  "cpu/icache/icache",
  "cpu/lsu/lsu",
  "cpu/lsu/llsc",
  "cpu/fpu/fpu",
  "cpu/fpu/rounding",
  "cpu/fpu/roundmode",
  "cpu/fpu/fpu_branch",

  "audio/atrac/addstreamdata",
  "audio/atrac/atractest",
  "audio/atrac/decode",
  "audio/atrac/getremainframe",
  "audio/atrac/getsoundsample",
  "audio/atrac/ids",
  "audio/atrac/resetpos",
  "audio/atrac/resetting",
  "audio/atrac/replay",
  "audio/atrac/stream",
  "audio/atrac/reset2",
  "audio/atrac/second/resetting",
  "audio/atrac/second/getinfo",
  "audio/atrac/second/needed",
  "audio/atrac/second/setbuffer",
  "audio/atrac/setdata",
  "audio/atrac/sas",
  "audio/atrac/c0mono",
  "audio/atrac/sasstream",
  "audio/atrac/headerfields",
  "audio/audiocodec/basic",
  "audio/audiocodec/at3param",
  "audio/audiocodec/at3errors",
  "audio/audiocodec/context",
  "audio/mp3/checkneeded",
  "audio/mp3/getbitrate",
  "audio/mp3/getchannel",
  "audio/mp3/getframenum",
  "audio/mp3/getloopnum",
  "audio/mp3/getmaxoutput",
  "audio/mp3/getmpegversion",
  "audio/mp3/getsamplerate",
  "audio/mp3/getsumdecoded",
  "audio/mp3/infotoadd",
  "audio/mp3/initresource",
  "audio/mp3/mp3test",
  "audio/mp3/notifyadd",
  "audio/mp3/release",
  "audio/mp3/reserve",
  "audio/mp3/setloopnum",
  "audio/mp3/stream",
  "audio/blocking/contend",
  "audio/blocking/channels",
  "audio/blocking/depth",
  "audio/blocking/errors",
  "audio/blocking/overhead",
  "audio/blocking/parked",
  "audio/blocking/oneshot",
  "audio/blocking/restlen",
  "audio/blocking/vaudio",
  "audio/sceaudio/reserve",
  "audio/sceaudio/datalen",
  "audio/sceaudio/input",
  "audio/sceaudio/routing",
  "audio/output2/changelength",
  "audio/output2/release",
  "audio/output2/reserve",
  "audio/output2/threads",
  "audio/reverb/basic",
  "audio/reverb/volume",
  "audio/sascore/sascore",
  "audio/sascore/adsrcurve",
  "audio/sascore/clipping",
  "audio/sascore/getheight",
  "audio/sascore/keyoff",
  "audio/sascore/keyon",
  "audio/sascore/noise",
  "audio/sascore/outputmode",
  "audio/sascore/pause",
  "audio/sascore/pcm",
  "audio/sascore/pitch",
  "audio/sascore/reinit",
  "audio/sascore/vag",
  "ccc/convertstring",
  "ctrl/ctrl",
  "ctrl/idle/idle",
  "ctrl/sampling/sampling",
  "ctrl/sampling2/sampling2",
  "ctrl/vblank",
  "ctrl/peekcost",
  "display/display",
  "display/hcount",
  "display/vblankmulti",
  "display/isstate",
  "display/setframebuf",
  "display/setmode",
  "display/vblankphase",
  "dmac/dmactest",
  "font/altcharcode",
  "font/charglyphimage",
  "font/charglyphimageclip",
  "font/charimagerect",
  "font/charinfo",
  "font/find",
  "font/fontinfo",
  "font/fontinfobyindex",
  "font/fontlist",
  "font/optimum",
  "font/resolution",
  "font/select",
  "font/shadowglyphimage",
  "font/shadowglyphimageclip",
  "font/shadowimagerect",
  "font/shadowinfo",
  "gpu/bounding/count",
  "gpu/bounding/planes",
  "gpu/bounding/vertexaddr",
  "gpu/bounding/viewport",
  "gpu/callbacks/ge_callbacks",
  "gpu/callstack/depth",
  "gpu/clipping/guardband",
  "gpu/clipping/homogeneous",
  "gpu/clipping/xycull",
  "gpu/clut/address",
  "gpu/clut/masks",
  "gpu/clut/offset",
  "gpu/clut/shifts",
  "gpu/commands/basic",
  "gpu/commands/blend",
  "gpu/commands/blend565",
  "gpu/commands/blocktransfer",
  "gpu/commands/cull",
  "gpu/commands/fog",
  "gpu/commands/light",
  "gpu/commands/material",
  "gpu/complex/complex",
  "gpu/depth/precision",
  "gpu/depth/transformprecision",
  "gpu/displaylist/alignment",
  "gpu/dither/dither",
  "gpu/exact/coverage",
  "gpu/exact/curves",
  "gpu/exact/lighting",
  "gpu/exact/lines",
  "gpu/exact/nearclip",
  "gpu/exact/pixel",
  "gpu/exact/planes",
  "gpu/exact/texture",
  "gpu/exact/transform",
  "gpu/filtering/linear",
  "gpu/filtering/mipmaplinear",
  "gpu/filtering/nearest",
  "gpu/filtering/precisionlinear2d",
  "gpu/filtering/precisionlinear3d",
  "gpu/filtering/precisionnearest2d",
  "gpu/filtering/precisionnearest3d",
  "gpu/ge/break",
  "gpu/ge/breakwait",
  "gpu/ge/callbackstate",
  "gpu/ge/context",
  "gpu/ge/edram",
  "gpu/ge/enqueueparam",
  "gpu/ge/get",
  "gpu/ge/intrsuspend",
  "gpu/ge/queue",
  "gpu/ge/queue2",
  "gpu/lighting/shademap",
  "gpu/lighting/specular",
  "gpu/primitives/bezier",
  "gpu/primitives/continue",
  "gpu/primitives/immediate",
  "gpu/primitives/indices",
  "gpu/primitives/invalidprim",
  "gpu/primitives/lines",
  "gpu/primitives/linestrip",
  "gpu/primitives/points",
  "gpu/primitives/rectangles",
  "gpu/primitives/spline",
  "gpu/primitives/trianglefan",
  "gpu/primitives/trianglestrip",
  "gpu/primitives/triangles",
  "gpu/reflection/reflection",
  "gpu/rendertarget/copy",
  "gpu/rendertarget/depal",
  "gpu/rendertarget/rendertarget",
  "gpu/signals/pause",
  "gpu/signals/pause2",
  "gpu/signals/suspend",
  "gpu/signals/sync",
  "gpu/stencil/writemask",
  "gpu/texcolors/dxt1",
  "gpu/texcolors/dxt3",
  "gpu/texcolors/dxt5",
  "gpu/texcolors/rgb565",
  "gpu/texcolors/rgba4444",
  "gpu/texcolors/rgba5551",
  "gpu/texfunc/add",
  "gpu/texfunc/blend",
  "gpu/texfunc/decal",
  "gpu/texfunc/modulate",
  "gpu/texfunc/replace",
  "gpu/texmtx/normals",
  "gpu/texmtx/prims",
  "gpu/texmtx/source",
  "gpu/texmtx/uvs",
  "gpu/textures/mipinvalid",
  "gpu/textures/mipmap",
  "gpu/textures/rotate",
  "gpu/textures/size",
  "gpu/transfer/invalid",
  "gpu/transfer/mirrors",
  "gpu/transfer/overlap",
  "gpu/triangle/triangle",
  "gpu/vertices/carry",
  "gpu/vertices/colors",
  "gpu/vertices/morph",
  # "gpu/vertices/texcoords",  #  See issue #19093
  "hash/hash",
  "hash/md5ctx",
  "hash/mt19937ctx",
  "hash/sha1ctx",
  "hle/check_not_used_uids",
  "intr/intr",
  "intr/kernel/intrhandler",
  "intr/mfic",
  "intr/enablesub",
  "intr/registersub",
  "intr/releasesub",
  "intr/releaseself/releaseself",
  "intr/disablepending/disablepending",
  "intr/suspended",
  "intr/vblank/vblank",
  "intr/delays/delays",
  "io/cwd/cwd",
  "io/file/file",
  "io/file/rename",
  "io/fatmsdevctl/fatmsdevctl",
  "io/xmbdevctl/xmbdevctl",
  "io/directory/directory",
  "io/stat/stat",
  "io/stat/readonly",
  "io/open/badparent",
  "io/async/async",
  "jpeg/create",
  "jpeg/delete",
  "jpeg/finish",
  "jpeg/init",
  "loader/bss/bss",
  "malloc/malloc",
  "net/parseuri/parse",
  "net/parseuri/edge",
  "net/parseuri/escape",
  "misc/dcache",
  "misc/deadbeef",
  "modules/cutrel/cutrel",
  "modules/cutrel/kernel/cutrel",
  "modules/idlist/idlist",
  "modules/loadrace/loadrace",
  "modules/nostart/nostart",
  "modules/queryinfo/queryinfo",
  "modules/selfunload/selfunload",
  "modules/startoptions/startoptions",
  "modules/startresult/startresult",
  "modules/unresolved/unresolved",
  "net/inet/blocking",
  "net/inet/addr",
  "net/inet/options",
  "net/inet/msg",
  "net/inet/limits",
  "net/inet/polledge",
  "net/inet/reuse",
  "net/inet/errnothread",
  "net/inet/apscan",
  "net/inet/apscan2",
  "net/http/ids",
  "net/npauth/ticketparam",
  "net/adhoc/abandon",
  "net/adhoc/alerts",
  "net/adhoc/apctlinit",
  "net/adhoc/edges",
  "net/adhoc/gamemode",
  "net/adhoc/limits",
  "net/adhoc/loopback",
  "net/adhoc/self",
  "net/adhoc/socketids",
  "net/adhoc/term",
  "misc/libc",
  "misc/sdkver",
  "misc/testgp",
  "misc/timeconv",
  "misc/reg",
  "mstick/mstick",
  "power/cpu",
  "power/power",
  "power/freq",
  "power/volatile/lock",
  "power/volatile/trylock",
  "power/volatile/unlock",
  "rtc/rtc",
  "rtc/arithmetic",
  "rtc/lookup",
  "rtc/convert",
  "string/string",
  "sysmem/freesize",
  "sysmem/memblock",
  "sysmem/sysmem",
  "sysmem/partitions",
  "sysmem/kernel/partitions",
  "sysmem/kernel/heap",
  "sysmem/volatile",
  "threads/alarm/alarm",
  "threads/alarm/cancel/cancel",
  "threads/alarm/pending/pending",
  "threads/alarm/refer/refer",
  "threads/alarm/set/set",
  "threads/callbacks/afterwait",
  "threads/callbacks/callbacks",
  "threads/callbacks/cancel",
  "threads/callbacks/cbtimeout",
  "threads/callbacks/check",
  "threads/callbacks/count",
  "threads/callbacks/create",
  "threads/callbacks/delete",
  "threads/callbacks/delivery",
  "threads/callbacks/exit",
  "threads/callbacks/intrnotify",
  "threads/callbacks/nested",
  "threads/callbacks/notify",
  "threads/callbacks/otherthread",
  "threads/callbacks/recursion",
  "threads/callbacks/refer",
  "threads/callbacks/releasewait",
  "threads/callbacks/waittypes",
  "threads/callbacks/noncbwait",
  "threads/events/events",
  "threads/events/cancel/cancel",
  "threads/events/clear/clear",
  "threads/events/create/create",
  "threads/events/delete/delete",
  "threads/events/poll/poll",
  "threads/events/refer/refer",
  "threads/events/set/set",
  "threads/events/wait/wait",
  "threads/fpl/fpl",
  "threads/fpl/allocate",
  "threads/fpl/cancel",
  "threads/fpl/create",
  "threads/fpl/delete",
  "threads/fpl/free",
  "threads/fpl/priority",
  "threads/fpl/refer",
  "threads/fpl/tryallocate",
  "threads/k0/k0",
  "threads/lwmutex/callbacks",
  "threads/lwmutex/create",
  "threads/lwmutex/delete",
  "threads/lwmutex/lock",
  "threads/lwmutex/priority",
  "threads/lwmutex/refer",
  "threads/lwmutex/try",
  "threads/lwmutex/try600",
  "threads/lwmutex/unlock",
  "threads/mbx/mbx",
  "threads/mbx/cancel/cancel",
  "threads/mbx/create/create",
  "threads/mbx/delete/delete",
  "threads/mbx/poll/poll",
  "threads/mbx/priority/priority",
  "threads/mbx/receive/receive",
  "threads/mbx/refer/refer",
  "threads/mbx/send/send",
  "threads/msgpipe/msgpipe",
  "threads/msgpipe/cancel",
  "threads/msgpipe/create",
  "threads/msgpipe/data",
  "threads/msgpipe/delete",
  "threads/msgpipe/receive",
  "threads/msgpipe/refer",
  "threads/msgpipe/send",
  "threads/msgpipe/tryreceive",
  "threads/msgpipe/trysend",
  "threads/mutex/cancel",
  "threads/mutex/create",
  "threads/mutex/delete",
  "threads/mutex/lock",
  "threads/mutex/mutex",
  "threads/mutex/priority",
  "threads/mutex/refer",
  "threads/mutex/try",
  "threads/mutex/unlock",
  "threads/mutex/unlock2",
  "threads/scheduling/dispatch",
  "threads/callbacks/combos",
  "threads/scheduling/delayzero",
  "threads/scheduling/dispatchwake",
  "threads/scheduling/mutexhandoff",
  "threads/scheduling/vblankwake",
  "threads/scheduling/readyqueue",
  "threads/scheduling/waittimeouts",
  "threads/scheduling/alarmcosts",
  "threads/semaphores/semaphores",
  "threads/semaphores/cancel",
  "threads/semaphores/create",
  "threads/semaphores/delete",
  "threads/semaphores/fifo",
  "threads/semaphores/poll",
  "threads/semaphores/priority",
  "threads/semaphores/refer",
  "threads/semaphores/signal",
  "threads/semaphores/wait",
  "threads/returnstatus/returnstatus",
  "threads/threads/change",
  "threads/threads/exitstatus",
  "threads/threads/extend",
  "threads/threads/refer",
  "threads/threads/release",
  "threads/threads/rotate",
  "threads/threads/stackfree",
  "threads/threads/start",
  "threads/threads/suspend",
  "threads/threads/terminate",
  "threads/threads/termsuspended",
  "threads/threads/threadend",
  "threads/threads/threadmanidlist",
  "threads/threads/threadmanidtype",
  "threads/threads/threads",
  "threads/tls/allocate",
  "threads/tls/create",
  "threads/tls/partition",
  "threads/tls/kernel/partition",
  "threads/threads/kernel/priority",
  "threads/tls/delete",
  "threads/tls/get",
  "threads/tls/free",
  "threads/tls/priority",
  "threads/tls/refer",
  "threads/tls/timeout",
  "threads/vpl/allocate",
  "threads/vpl/cancel",
  "threads/vpl/create",
  "threads/vpl/delete",
  "threads/vpl/fifo",
  "threads/vpl/free",
  "threads/vpl/order",
  "threads/vpl/priority",
  "threads/vpl/refer",
  "threads/vpl/try",
  "threads/vpl/vpl",
  "threads/vtimers/vtimer",
  "threads/vtimers/cancelhandler",
  "threads/vtimers/create",
  "threads/vtimers/delete",
  "threads/vtimers/getbase",
  "threads/vtimers/gettime",
  "threads/vtimers/interrupt",
  "threads/vtimers/pending/pending",
  "threads/vtimers/pending/cancelpending",
  "threads/vtimers/refer",
  "threads/vtimers/sethandler",
  "threads/vtimers/settime",
  "threads/vtimers/start",
  "threads/vtimers/stop",
  "threads/wakeup/wakeup",
  "utility/dialog/abort",
  "utility/dialog/htmlviewer",
  "utility/dialog/priority",
  "utility/dialog/sizes",
  "utility/dialog/status",
  "utility/msgdialog/abort",
  "utility/savedata/autosave",
  "utility/savedata/shutdownstatus",
  "utility/savedata/noupdate",
  "utility/savedata/initstatus",
  "utility/savedata/filelist",
  "utility/savedata/getsize",
  "utility/savedata/listtimes",
  "utility/savedata/makedata",
  "utility/savedata/nomemstick",
  "utility/systemparam/systemparam",
  "umd/api/api",
  "umd/callbacks/umd",
  "umd/wait/wait",
  "umd/register",
  "video/mpeg/cscvme",
  "video/mpeg/cscmirror",
  "video/mpeg/ringbuffer/avail",
  "video/mpeg/ringbuffer/construct",
  "video/mpeg/ringbuffer/destruct",
  "video/mpeg/ringbuffer/memsize",
  "video/mpeg/ringbuffer/packnum",
  "video/psmfplayer/break",
  "video/psmfplayer/create",
  "video/psmfplayer/delete",
  "video/psmfplayer/getaudiodata",
  "video/psmfplayer/getaudiooutsize",
  "video/psmfplayer/getcurrentpts",
  "video/psmfplayer/getcurrentstatus",
  "video/psmfplayer/getcurrentstream",
  "video/psmfplayer/getpsmfinfo",
  "video/psmfplayer/releasepsmf",
  "video/psmfplayer/selectspecific",
  "video/psmfplayer/setpsmf",
  "video/psmfplayer/settempbuf",
  "video/psmfplayer/stop",
  # Two-console tests: run on two instances, through the built-in relay and in P2P (see run_pair_tests).
  "net/adhoc/pair/basic",
  "net/adhoc/pair/joindata",
  "net/adhoc/pair/joinrace",
  "net/adhoc/pair/leftdata",
  "net/adhoc/pair/leftptp",
  "net/adhoc/pair/listsizes",
  "net/adhoc/pair/matching",
  "net/adhoc/pair/matching2",
  "net/adhoc/pair/matching3",
  "net/adhoc/pair/matchingorder",
  "net/adhoc/pair/pdpleave",
  "net/adhoc/pair/ptpmsg",
  "net/adhoc/pair/ptppoll",
  "net/adhoc/pair/scaninfo",
  "net/adhoc/pair/vanish",
]

# Broken tests
# -b flag runs these.

# Tests that don't pass yet on an architecture we can only reach through emulation. Pass
# --known-failures=<arch> to drop them from the run, so CI can still catch anything *new* breaking
# while these stay outstanding. Keep a reason next to each one, and delete entries as they're fixed
# rather than letting the list rot. An entry ending in "/" covers every test under it.
known_failures = {
  "riscv64": [
    # No flush-to-zero: the ISA has no control for it, so a denormal result survives where the
    # PSP would have flushed it. Everything else in this test passes.
    "cpu/fpu/fpu",
    # The ISA returns the canonical NaN (0x7fc00000) from every operation, never the operand's
    # NaN, so a negative or signaling NaN input loses its sign and payload. Everything else passes.
    "cpu/fpu/roundmode",
    # Two instances under QEMU can't keep the timing the tests need, so they fail at random.
    "net/adhoc/pair/",
  ],
  "loongarch64": [
    "cpu/fpu/fpu",
    # As on riscv64.
    "net/adhoc/pair/",
  ],
  "armhf": [],
}

# Two-console tests that don't pass yet in one of the two ways run_pair_tests runs them. Same rules as above.
pair_known_failures = {
  "relay": [
    # A PTP connect to a port nobody listens on isn't refused: the relay holds it while it waits for a
    # listener, so it times out instead.
    "net/adhoc/pair/basic",
  ],
  "p2p": [],
}
if platform.system() == "Windows":
  # Windows retries a refused TCP connect for about a second before reporting it, which at the tests'
  # 800% speed is far longer than a PSP's refusal.
  pair_known_failures["p2p"].append("net/adhoc/pair/basic")

ADHOC_MODES = ["relay", "p2p"]

# Single-console ad hoc tests that don't pass yet in one of the two data modes. Same rules as above.
adhoc_known_failures = {
  "relay": [
    # One console can only talk to itself, which on a PSP never leaves the console: a PTP connect to
    # itself is up at once. The relay sends it through the server, which takes a round trip.
    "net/adhoc/alerts",
  ],
  "p2p": [],
}

_relay_ini = None

def relay_ini_path():
  # A config that makes headless use the built-in server's relay (like Tools/adhoc_multi.py --relay).
  global _relay_ini
  if _relay_ini is None:
    import tempfile
    f = tempfile.NamedTemporaryFile("w", suffix=".ini", delete=False)
    f.write("[Network]\nproAdhocServer = 127.0.0.1\nAdhocServerRelayMode = 1\n")
    f.close()
    _relay_ini = f.name
  return _relay_ini

# Tests that exercise HLE code and barely any of the game's, so one CPU backend covers them.
# --skip-cpu-independent leaves them out of the runs that repeat the suite with each backend, and
# --only-cpu-independent runs just them.
CPU_INDEPENDENT_PREFIXES = (
  "net/",
)

tests_next = [
# These are the next tests up for fixing. These run by default.
  "cpu/fpu/fcr",
  "cpu/vfpu/prefix_consume",  # see the pspautotests commit for what differs per core
  "cpu/vfpu/prefix_sat",
  "cpu/vfpu/prefix_unpack",  # an invalid swizzle replays an earlier prefixed value, not emulated
  "cpu/vfpu/vbranch_hazard",  # VFPU pipeline latencies, which a compiler pads for; not emulated
  "cpu/vfpu/specials",  # vcmp on denormals, NaN canonicalization and denormal flush in vbfy/vocp/vavg/vfad/vsocp
  "cpu/vfpu/overlap_vcrsp",  # vcrsp overlapping its source, which the assembler refuses; the hardware doesn't read-before-write
  "cpu/fpu/fpu_branch_hazard",  # a bc1x right after c.xx.s sees the old condition; the compiler pads for it, not emulated
  "cpu/fpu/fpu_nan",  # 0/0 and inf-inf give 0x7fc00000; x86 hosts make 0xffc00000, and a check per op isn't worth it
  "cpu/lsu/cacheop",  # the data cache is write-back and the uncached mirror shows it; not emulated
  "cpu/vfpu/prefixes",
  "cpu/vfpu/vector",
  "cpu/vfpu/vregs",
  "cpu/fpu/denormal",  # see docs/cpu-equivalence.md for these four
  "cpu/vfpu/fcr31",
  "cpu/vfpu/nan_gen",
  "cpu/vfpu/undefined",
  "audio/sceaudio/output",
  "display/multiphase",  # Multi(n) counts from where the thread's last vblank wait ended
  "display/waitcontext",  # sceDisplayGetVblankRest, and WaitVblank from interrupts or with dispatch off
  "display/foreground",  # IsForeground only changes at the vblank
  "display/pointers",  # kernel and NULL out pointers, and the address mirrors SetFrameBuf accepts
  "audio/sascore/mixloss",  # quality losses in the hardware's mix that we don't copy
  "audio/sascore/setadsr",
  "audio/mp3/init",
  "audio/output2/frequency",
  "audio/output2/rest",
  "font/fonttest",
  "font/newlib",
  "font/open",
  "font/openfile",
  "font/openmem",
  "gpu/displaylist/state",
  "gpu/ge/edramswizzle",
  "gpu/ge/kernel/edramsize",  # recorded on a slim (4MB EDRAM)
  "gpu/primitives/indices32",
  "gpu/signals/continue",
  # Old SDK: a stall update from inside a SUSPEND handler is remembered, but not applied to the GE. See docs/sceGe.md.
  "gpu/signals/handlercalls",
  "gpu/signals/jumps",
  "gpu/signals/simple",
  "gpu/simple/simple",
  "gpu/textures/mipunset",  # DXT1 with stride 0 at a constant level 1 filters in black at (1,1)
  "intr/waits",
  "me/audiofifo",  # needs the Media Engine on, and Sony's ME firmware installed
  "me/vram",  # needs the Media Engine on, and Sony's ME firmware installed
  "sysmem/kernel/heapgrow",
  "io/io/io",
  "io/iodrv/iodrv",
  "io/shortname/shortname",
  "io/open/tty0",
  "jpeg/csc",
  "jpeg/decode",
  "jpeg/decodes",
  "jpeg/decodeycbcr",
  "jpeg/decodeycbcrs",
  "jpeg/getoutputinfo",
  "jpeg/mjpegcsc",
  # Doesn't work on a PSP for security reasons, hangs in PPSSPP currently.
  # Commented out to make tests run much faster.
  #"modules/loadexec/loader",
  "modules/unloadfill/unloadfill",
  "net/http/http",
  "net/adhoc/adhocctl",  # a second Init fails and leaves adhocctl uninitialized; also the Scan state race below
  "net/adhoc/ctlinit",  # GetState right after Scan: 2 here, still 0 on a PSP for under 1 ms (net/adhoc/scanstate)
  "net/adhoc/matching",  # GetHelloOpt reports the hello length + 16; what the 16 bytes are is unknown
  "net/adhoc/pdp",  # PdpCreate takes any MAC as the local one, for savestates made with another MAC
  "net/adhoc/poll",  # P2P: a peer's close isn't seen while its data is still unread
  "net/adhoc/ptp",  # the PdpCreate MAC as in pdp; a self-connect is established at open; through the relay, a refused connect times out instead of CONNECTION_REFUSED
  "net/inet/bind",
  "net/inet/poll",
  "net/inet/errors",
  "net/inet/states",
  "net/inet/offline",
  "net/inet/stats",
  "net/inet/tcp",
  "net/inet/udp",
  "net/inet/socktypes",  # Type 10 passes; the non-blocking connect errno and mixed TCP/type 10 connects don't.
  "net/primary/ether",
  # Two-console tests: run on two instances, through the built-in relay and in P2P (see run_pair_tests).
  "net/adhoc/discover",  # A console alone sleeps until another comes near; PPSSPP wakes at once
  "net/adhoc/pair/discover",  # Same, and the host sees a joiner before the joiner sees it (the host leaves first)
  "net/adhoc/pair/flow",  # PDP matches; the PTP send and receive windows aren't emulated
  "net/adhoc/pair/gamemode",
  "net/adhoc/pair/joinptp",  # A PTP connection comes up before the peer is in the peer list; on a PSP only after
  "net/adhoc/pair/lifecycle",
  "net/adhoc/pair/ptpsendlen",  # A send that doesn't fit takes nothing rather than what fits, and as in flow, a sender's buffer doesn't stay full while the receiver doesn't read
  "sysmem/partition",
  # These two mbx tests only appeared to work because they papered over bugs 


  "threads/scheduling/scheduling",
  "threads/threads/create",
  "threads/tls/memory",
  "umd/io/umd_io",
  "umd/raw_access/raw_access",
  "utility/msgdialog/dialog",
  "utility/savedata/idlist",
  # These tests appear to be broken and just hang.
  #"utility/savedata/deletebroken",
  #"utility/savedata/deletedata",
  #"utility/savedata/deleteemptyfilename",
  #"utility/savedata/loadbroken",
  #"utility/savedata/loaddata",
  #"utility/savedata/loademptyfilename",
  #"utility/savedata/saveemptyfilename",
  "utility/savedata/secureversion",
  "utility/savedata/sizes",
  "video/mp4/avchold",  # needs Sony's mp4 and mpeg modules: --disable-hle=0x110, see docs/pspautotests.md
  "video/mpeg/basic",
  "video/mpeg/decodeend",  # needs Sony's mpeg module, as avchold
  "video/mpeg/decoderepeat",  # needs Sony's mpeg module, as avchold
  "video/mpeg/deletetiming",
  "video/pmf/pmf",
  "video/pmf_simple/pmf_simple",
  "video/psmfplayer/basic",
  "video/psmfplayer/configplayer",
  "video/psmfplayer/getvideodata",
  "video/psmfplayer/playmode",
  "video/psmfplayer/selectstream",
  "video/psmfplayer/setpsmfoffset",
  "video/psmfplayer/start",
  "video/psmfplayer/update",
]


# Tests that need extra headless flags, so they run in a headless process of their own. The flags
# have to match how the .expected was recorded.
test_flags = {
  "utility/savedata/nomemstick": ["--no-memstick"],
}

# The ad hoc tests create groups, so they need a server to log in to, and they wait for its replies
# in real time.
# They run faster than PSP speed: timeouts and delays are in emulated time, and only the local network
# round trips stay real. The instances of a pair test keep in step in emulated time (Tools/adhoc_multi.py),
# so one a busy machine runs slower holds the other back instead of falling behind it. Every hop through
# the relay waits a millisecond or so of real time, which the speed multiplies, so relay mode runs slower
# (it hardly gains above 8x anyway). The single-console tests run at 8x too: the first login to the
# server they start takes real time, a few hundred ms on a Windows runner, and a group request gives up
# after 5 emulated seconds. ADHOC_SPEED overrides all of them.
ADHOC_SPEEDS = {"relay": os.environ.get("ADHOC_SPEED", "800"), "p2p": os.environ.get("ADHOC_SPEED", "1600")}
ADHOC_SINGLE_SPEED = os.environ.get("ADHOC_SPEED", "800")
ADHOC_FLAGS = ["--adhoc-server", "--realtime", "--timeout-wall=60"]

def flags_for(test):
  if test in test_flags:
    return test_flags[test]
  if test.startswith("net/adhoc/"):
    # A new port offset each run: a connection the last run made with the same ports is still in TCP
    # TIME_WAIT for a while, and connecting again fails. The tests' ports go up to 31000 (game mode's), and
    # have to stay below Linux's ephemeral ports (32768 and up), which outgoing connections hold.
    return ADHOC_FLAGS + ["--port-offset=%d" % random.randrange(1, 1700)]
  return None

def is_pair_test(test):
  # A two-console test is a set of programs, NAME_host.prx and NAME_client.prx.
  return os.path.exists(TEST_ROOT + test + "_host.prx")


# These are the tests we ignore (not important, or impossible to run)
tests_ignored = [
  "kirk/kirk",
  "me/me",
]



def init():
  global PPSSPP_EXE, TEST_ROOT
  if not os.path.exists("pspautotests"):
    if os.path.exists(os.path.dirname(__file__) + "/pspautotests"):
      TEST_ROOT = os.path.dirname(__file__) + "/pspautotests/tests/";
    else:
      print("Please run git submodule init; git submodule update;")
      sys.exit(1)

  if not os.path.exists(TEST_ROOT + "cpu/cpu_alu/cpu_alu.prx"):
    print("Please install the pspsdk and run make in common/ and in all the tests")
    print("(checked for existence of cpu/cpu_alu/cpu_alu.prx)")
    sys.exit(1)

  possible_exes = [glob.glob(f) for f in PPSSPP_EXECUTABLES]
  possible_exes = [x for sublist in possible_exes for x in sublist]
  existing = filter(os.path.exists, possible_exes)
  if existing:
    PPSSPP_EXE = max((os.path.getmtime(f), f) for f in existing)[1]
  else:
    PPSSPP_EXE = None

  if not PPSSPP_EXE:
    print("PPSSPPHeadless executable missing, please build one.")
    sys.exit(1)

def cpu_backend(args):
  # Which backend headless will end up on, given the args we hand through to it. Headless defaults
  # to the JIT, and a later flag overrides an earlier one, like its own parsing in Core/CmdLine.cpp.
  backend = 'jit'
  for arg in args:
    if arg.startswith('--cpu='):
      backend = arg[len('--cpu='):]
  return backend

# Every failure of the whole run, from every headless and adhoc_multi.py run in it, listed again at the
# end so a long log needn't be searched (or the run repeated) to find out what failed.
all_failures = []

def collect_failures(command, label, pair=False):
  suffix = " [%s]" % label if label else ""
  if pair:
    # adhoc_multi.py: "FAIL net/adhoc/pair/basic_client [relay]". It also passes on each instance's
    # own headless output, whose "Failed tests:" would count every failure twice.
    for line in command.output or []:
      m = re.match(r"^FAIL (\S+ \[\w+\])", line)
      if m:
        all_failures.append(m.group(1))
    return
  if command.timeout:
    # Killed before it could report, so name what it was running.
    tests = (command.data or " ".join(command.cmd)).splitlines()
    shown = ", ".join(os.path.splitext(os.path.relpath(t, TEST_ROOT))[0] if os.path.isabs(t) or t.startswith(TEST_ROOT) else t for t in tests[:5])
    all_failures.append("timed out: %s%s%s" % (shown, " and %d more" % (len(tests) - 5) if len(tests) > 5 else "", suffix))
  in_list = False
  for line in command.output or []:
    if line.startswith("Failed tests:"):
      in_list = True
      continue
    if in_list:
      if line.startswith("  ") and line.strip():
        all_failures.append(line.strip() + suffix)
        continue
      in_list = False

def run_tests(test_list, args, label=None):
  global PPSSPP_EXE, TIMEOUT
  returncode = 0
  timeout = CPU_TIMEOUTS.get(cpu_backend(args), TIMEOUT)
  # Debug builds are several times slower, enough for the heavier tests to brush the limit.
  if 'Debug' in os.path.normpath(PPSSPP_EXE).split(os.sep):
    timeout *= DEBUG_TIMEOUT_SCALE
  # Tests that need longer bring their own.
  for arg in args:
    if arg.startswith('--timeout-wall='):
      timeout = int(arg[len('--timeout-wall='):])

  test_filenames = []
  for test in test_list:
    # Try prx first
    elf_filename = TEST_ROOT + test + ".prx"
    if not os.path.exists(elf_filename):
      print("WARNING: no prx, trying elf")
      elf_filename = TEST_ROOT + test + ".elf"

    test_filenames.append(elf_filename)

  if len(test_filenames):
    # TODO: Maybe --compare should detect --graphics?
    cmdline = [PPSSPP_EXE, '--root', TEST_ROOT + '../', '--compare', '--timeout-wall=' + str(timeout), '@-']
    cmdline.extend([i for i in args if i not in ['-g', '-m', '-b'] and not i.startswith('--timeout-wall=')])
    # A memory stick of the tests' own, so they neither write into the user's nor see its firmware.
    if not any(i.startswith('--memstick') for i in cmdline):
      cmdline.append('--memstick=' + os.path.join(os.path.dirname(os.path.abspath(PPSSPP_EXE)), 'memstick'))

    c = Command(cmdline, '\n'.join(test_filenames))
    returncode = c.run(timeout * len(test_filenames))
    collect_failures(c, label)
    if c.timeout:
      returncode = returncode or 1

    print("Ran " + ' '.join(cmdline))

  return returncode

def pair_instances(test):
  # The host, the client, and client2, client3... if there are more.
  n = 2
  while os.path.exists(TEST_ROOT + test + "_client%d.prx" % n):
    n += 1
  return n

def missing_loopback_addresses(count):
  # In P2P mode instance N binds to 127.0.0.N. Linux and Windows route all of 127/8 to the loopback;
  # macOS only has the addresses that were added.
  missing = []
  for n in range(2, count + 1):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
      s.bind(("127.0.0.%d" % n, 0))
    except OSError:
      missing.append("127.0.0.%d" % n)
    finally:
      s.close()
  return missing

# P2P tests that couldn't run for want of a loopback address, reported as a failure at the end.
pair_tests_without_loopback = []

def run_pair_tests(test_list, args, modes):
  # Each instance needs its own process, so Tools/adhoc_multi.py starts them, the host running the
  # built-in ad hoc server. Each test runs through the server's relay (aemu_postoffice) and in P2P,
  # where the instances talk to each other directly from 127.0.0.1, 127.0.0.2 and so on.
  returncode = 0
  for mode in modes:
    tests = [t for t in test_list if t not in pair_known_failures[mode]]
    skipped = [t for t in test_list if t in pair_known_failures[mode]]
    if skipped:
      print("Skipping %d known failures in %s mode: %s" % (len(skipped), mode, ", ".join(skipped)), flush=True)
    if mode == "p2p":
      runnable = [t for t in tests if not missing_loopback_addresses(pair_instances(t))]
      pair_tests_without_loopback.extend(t for t in tests if t not in runnable)
      if len(runnable) < len(tests):
        print("WARNING: skipping %d P2P tests, which need loopback addresses this machine doesn't have." % (len(tests) - len(runnable)), flush=True)
      tests = runnable
    if not tests:
      continue
    cmdline = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'Tools', 'adhoc_multi.py'), '--headless', PPSSPP_EXE]
    if mode == "relay":
      cmdline.append('--relay')
    cmdline.extend([i for i in args if i not in ['-g', '-m', '-b', '--teamcity']])
    cmdline.append("--speed=" + ADHOC_SPEEDS[mode])
    cmdline.extend(tests)
    c = Command(cmdline)
    returncode = c.run(None) or returncode
    collect_failures(c, None, pair=True)
    print("Ran " + ' '.join(cmdline))
  return returncode

def main():
  init()
  tests = []
  args = []
  teamcity = False
  skip_arch = None
  adhoc_modes = ADHOC_MODES
  # Ours: None runs everything, "skip" or "only" leaves out or keeps just the CPU-independent tests.
  cpu_independent = None
  for arg in sys.argv[1:]:
    if arg == '--teamcity':
      args.append(arg)
      teamcity = True
    elif arg == '--skip-cpu-independent':
      cpu_independent = "skip"
    elif arg == '--only-cpu-independent':
      cpu_independent = "only"
    elif arg.startswith('--known-failures='):
      # Ours, not headless's - don't pass it through.
      skip_arch = arg[len('--known-failures='):]
      if skip_arch not in known_failures:
        print("Unknown architecture for --known-failures: " + skip_arch)
        sys.exit(1)
    elif arg.startswith('--adhoc-mode='):
      # Ours: which of relay and p2p the two-console tests run in (both by default).
      adhoc_modes = [arg[len('--adhoc-mode='):]]
      if adhoc_modes[0] not in ADHOC_MODES:
        print("Unknown --adhoc-mode: " + adhoc_modes[0])
        sys.exit(1)
    elif arg[0] == '-':
      args.append(arg)
    else:
      tests.append(arg)

  if not tests:
    if '-g' in args:
      tests = tests_good
    elif '-b' in args:
      tests = tests_next
    else:
      tests = tests_next + tests_good
  elif '-m' in args and '-g' in args:
    tests = [i for i in tests_good if i.startswith(tests[0])]
  elif '-m' in args and '-b' in args:
    tests = [i for i in tests_next if i.startswith(tests[0])]
  elif '-m' in args:
    tests = [i for i in tests_next + tests_good if i.startswith(tests[0])]

  if skip_arch:
    def is_known_failure(t):
      return any(t == k or (k.endswith("/") and t.startswith(k)) for k in known_failures[skip_arch])
    skipped = [t for t in tests if is_known_failure(t)]
    tests = [t for t in tests if not is_known_failure(t)]
    if skipped:
      print("Skipping %d known failures on %s: %s" % (len(skipped), skip_arch, ", ".join(skipped)))

  if cpu_independent:
    independent = [t for t in tests if t.startswith(CPU_INDEPENDENT_PREFIXES)]
    if cpu_independent == "skip":
      tests = [t for t in tests if t not in independent]
      print("Skipping %d tests that don't depend on the CPU backend" % len(independent))
    else:
      print("Skipping %d tests that depend on the CPU backend" % (len(tests) - len(independent)))
      tests = independent

  pair =[t for t in tests if is_pair_test(t)]
  tests = [t for t in tests if t not in pair]
  plain = [t for t in tests if flags_for(t) is None]
  returncode = run_tests(plain, args)
  for test in tests:
    if flags_for(test) is None:
      continue
    if not test.startswith("net/adhoc/"):
      returncode = run_tests([test], args + flags_for(test)) or returncode
      continue
    # The ad hoc tests talk through the built-in server, in both data modes, like run_pair_tests.
    for mode in adhoc_modes:
      if test in adhoc_known_failures[mode]:
        print("Skipping known failure in %s mode: %s" % (mode, test), flush=True)
        continue
      print("%s mode:" % mode, flush=True)
      mode_flags = ["--speed=" + ADHOC_SINGLE_SPEED] + (["--appendconfig=" + relay_ini_path()] if mode == "relay" else [])
      returncode = run_tests([test], args + flags_for(test) + mode_flags, mode) or returncode
  if pair:
    returncode = run_pair_tests(pair, args, adhoc_modes) or returncode
  if pair_tests_without_loopback:
    missing = missing_loopback_addresses(max(pair_instances(t) for t in pair_tests_without_loopback))
    print("FAILED: %d P2P tests didn't run, for want of %s: %s" % (len(pair_tests_without_loopback), ", ".join(missing), ", ".join(pair_tests_without_loopback)))
    print("Add the addresses with: " + "; ".join("sudo ifconfig lo0 alias %s up" % a for a in missing))
    all_failures.extend("%s [p2p, not run]" % t for t in pair_tests_without_loopback)
    returncode = 1
  print()
  if all_failures:
    print("FAILED: %d test(s) in this run:" % len(all_failures))
    for failure in all_failures:
      print("  " + failure)
  elif returncode:
    print("FAILED, but no test reported failing (a run exited with %d)." % returncode)
  else:
    print("All tests passed.")
  if teamcity:
    return 0
  return returncode

if __name__ == "__main__":
  sys.exit(main())
