# QNX setup (Phase 0 findings)

Everything below was observed with a command, not assumed.

## Path chosen

**Windows SDP 8.0 host (build) + QEMU with KVM inside WSL2 (target).**

- The SDP was installed with the Windows QNX Software Center (`qnx-setup-2.0.4-202501021438-win.exe`) into `C:\Users\<you>\qnx800`.
- VirtualBox was tried first and rejected: with WSL2 on, Hyper-V owns AMD-V, so VirtualBox falls back to the Hyper-V NEM backend (`VBox.log`: `HM: HMR3Init: Attempting fall back to NEM: AMD-V is not available`). The QNX guest stalled at `QNX v1.2d Boot Loader: qnx_sdp.ifs ...`.
- `mkqnximage --type=qemu` builds fine on Windows. The image is booted from WSL by `scripts/run_qemu.sh`, which copies the arguments of `mkqnximage/qemu/runimage` but swaps the host bridge for QEMU user networking with `hostfwd tcp::2222-:22`. KVM is used (`accel: KVM`), so virtualization label = **QEMU+KVM (nested under WSL2/Hyper-V)**.

## Host

| Item | Observed |
|---|---|
| Host OS | Windows 11, AMD Ryzen 7 7730U, 16 logical CPUs, 15.4 GB RAM |
| WSL2 | Ubuntu 26.04 LTS, kernel 6.18.33.2-microsoft-standard-WSL2, `/dev/kvm` present, user in group `kvm` |
| QEMU | `QEMU emulator version 10.2.1 (Debian 1:10.2.1+ds-1ubuntu3.4)` (apt package `qemu-system-x86`) |
| SDP env | `C:\Users\<you>\qnx800\qnxsdp-env.bat`, wrapped by `scripts\qnx.cmd` |
| qcc | `qcc -V`: gcc 12.2.0, targets `gcc_ntox86_64` (default), `gcc_ntoaarch64le` and C++ variants |
| mkqnximage | `C:\Users\<you>\qnx800\host\common\bin\mkqnximage` |

## Target

Built in `C:\Users\<you>\qnxvm\tw_qemu` with:

```
scripts\qnx.cmd mkqnximage --type=qemu --cpu=4 --ram=1G --hostname=threadwarden --ssh-ident=C:/Users/<you>/qnxvm/tw_ed25519.pub --sshd-pregen=yes --noprompt
```

`ssh qnx "uname -a; pidin info"`:

```
QNX threadwarden 8.0.0 2025/07/30-19:24:08EDT x86pc x86_64
CPU:X86_64 Release:8.0.0  FreeMem:861MB/1023MB BootTime:Dec 15 03:34:48 UTC 2026
Processes: 21, Threads: 117
Processor1: 10815026 AMD I86 F25M80S0 1996MHz FPU
Processor2: 10815026 AMD I86 F25M80S0 1995MHz FPU
Processor3: 10815026 AMD I86 F25M80S0 1993MHz FPU
Processor4: 10815026 AMD I86 F25M80S0 1973MHz FPU
```

4 CPUs: RT core = 3, Warden core = 2, shell/sshd free on 0 and 1. Shell and sshd run at priority 10.

## hello_qnx (step 5)

```
$ file build/hello_qnx
build/hello_qnx: ELF 64-bit LSB pie executable, x86-64, version 1 (SYSV), dynamically linked, interpreter /usr/lib/ldqnx-64.so.2, ...
$ ssh qnx /data/home/root/hello_qnx
hello from QNX 8.0.0 2025/07/30-19:24:08EDT x86pc
num_cpu=4 clock_res_ns=1000000
```

Clock resolution is 1 ms, matching the spec's note that timers are tick-aligned to 1 ms.

## Headers (step 6), from `C:\Users\<you>\qnx800\target\qnx\usr\include`

```
sched.h:56:          #define SCHED_SPORADIC  4
sched.h:111-114:     #define sched_ss_low_priority  __sched_ss_low_priority
                     #define sched_ss_max_repl      __sched_ss_max_repl
                     #define sched_ss_repl_period   __sched_ss_repl_period
                     #define sched_ss_init_budget   __sched_ss_init_budget
                     (guarded by __EXT_QNX || __EXT_POSIX1_200112)
sys/target_nto.h:    struct sched_param { _INT32 sched_priority; _INT32 sched_curpriority;
                       union { _INT32 __reserved[8];
                         struct { _INT32 __ss_low_priority; _INT32 __ss_max_repl;
                                  struct timespec __ss_repl_period;
                                  struct timespec __ss_init_budget; } __ss; } __ss_un; }
limits.h:170:        #define _POSIX_SS_REPL_MAX  4
limits.h:171:        #define SS_REPL_MAX         USHRT_MAX
sys/neutrino.h:432:  #define _NTO_TCTL_RUNMASK   4
pthread.h:428:       extern int pthread_getcpuclockid(pthread_t __id, clockid_t *__clock_id);
```

`SS_REPL_MAX` is `USHRT_MAX` on SDP 8.0, so `max_repl = 5` is well inside the limit.

## Gotchas hit (and fixed)

1. `ssh-keygen -N '""'` from PowerShell set the passphrase to the two characters `""`. Fixed with `ssh-keygen -p -P '""' -N ''`.
2. The `.pub` file had CRLF; harmless for sshd but rewritten with LF.
3. Debugged auth with the serial console (`scripts/serial_cmd.py`, a QEMU unix socket at `/tmp/tw_serial.sock`) and `sshd -ddd -f /system/etc/ssh/sshd_config -E /tmp/sshd.log`.
