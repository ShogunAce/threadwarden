# ThreadWarden codelab: contain a runaway thread on QNX 8.0

Every step here was run on the author's machine (Windows 11 + WSL2 Ubuntu). Outputs are real.

## Step 0: Set up a QNX 8.0 target you can ssh into

### 0.1 Install the SDP

1. Get a free non-commercial QNX SDP 8.0 license from your myQNX account.
2. Install QNX Software Center for Windows, sign in, and install QNX SDP 8.0 to `C:\Users\<you>\qnx800`.
3. Check the toolchain:

```powershell
cmd /c "call %USERPROFILE%\qnx800\qnxsdp-env.bat >nul && qcc -V"
```

You should see `12.2.0,gcc_ntox86_64 (default)` in the list.

### 0.2 Get KVM-accelerated QEMU in WSL2

VirtualBox will not work well here: with WSL2 installed, Hyper-V owns the CPU's virtualization, and VirtualBox drops to a slow fallback in which the QNX boot loader stalls. Use QEMU with KVM inside WSL2 instead:

```bash
sudo apt-get install -y qemu-system-x86
sudo usermod -aG kvm $USER     # then open a new WSL session
ls -l /dev/kvm                 # must exist
```

### 0.3 Build the image on Windows

```powershell
ssh-keygen -q -t ed25519 -N "" -f C:\Users\<you>\qnxvm\tw_ed25519
mkdir C:\Users\<you>\qnxvm\tw_qemu; cd C:\Users\<you>\qnxvm\tw_qemu
<repo>\scripts\qnx.cmd mkqnximage --type=qemu --cpu=4 --ram=1G --hostname=threadwarden --ssh-ident=C:/Users/<you>/qnxvm/tw_ed25519.pub --sshd-pregen=yes --noprompt
```

Use at least 2 CPUs (4 recommended). A runaway priority-50 thread on a single-core target would starve the shell and sshd.

Careful in PowerShell: `-N '""'` sets a passphrase of two quote characters. Use `-N ""` as above.

### 0.4 Boot it from WSL and ssh in

```bash
cp /mnt/c/Users/<you>/qnxvm/tw_ed25519 ~/.ssh/ && chmod 600 ~/.ssh/tw_ed25519
bash scripts/run_qemu.sh start          # prints "accel: KVM"; set VM_DIR=... first if your image is not in <user>/qnxvm/tw_qemu
ssh -i ~/.ssh/tw_ed25519 -p 2222 root@localhost "uname -a; pidin info"
```

```
QNX threadwarden 8.0.0 2025/07/30-19:24:08EDT x86pc x86_64
CPU:X86_64 Release:8.0.0  FreeMem:861MB/1023MB ...
Processor1: 10815026 AMD I86 F25M80S0 1996MHz FPU
... (4 processors)
```

The project scripts use an ssh alias named `qnx`. Create it once:

```bash
cat > ~/.ssh/config.tw <<'CFG'
Host qnx
  HostName localhost
  Port 2222
  User root
  IdentityFile ~/.ssh/tw_ed25519
  StrictHostKeyChecking no
  UserKnownHostsFile /dev/null
  LogLevel ERROR
  BatchMode yes
CFG
touch ~/.ssh/config && chmod 600 ~/.ssh/config
grep -q 'Include config.tw' ~/.ssh/config || sed -i '1i Include config.tw' ~/.ssh/config
[ -s ~/.ssh/config ] || echo 'Include config.tw' > ~/.ssh/config
ssh qnx uname -a                        # must print "QNX threadwarden 8.0.0 ..."
```

Host key checking is off because this is a throwaway VM on localhost. Do not copy that setting for a real target.

### 0.5 Hello, QNX

```powershell
scripts\qnx.cmd qcc -Vgcc_ntox86_64 -Wall -o build\hello_qnx qnx\hello\hello_qnx.c
```

```bash
scp -P 2222 -i ~/.ssh/tw_ed25519 build/hello_qnx root@localhost:/data/home/root/
ssh -p 2222 -i ~/.ssh/tw_ed25519 root@localhost /data/home/root/hello_qnx
```

```
hello from QNX 8.0.0 2025/07/30-19:24:08EDT x86pc
num_cpu=4 clock_res_ns=1000000
```

## Step 1: Build and deploy ThreadWarden

```powershell
scripts\qnx.cmd make -C qnx          # qcc -Vgcc_ntox86_64 ... -o build/threadwarden
```

```bash
bash scripts/deploy.sh               # scp to /data/home/root/threadwarden on the target
```

## Step 2: Watch a runaway starve the controller, then contain it

```bash
bash scripts/run_mode.sh baseline    my_baseline    build/my_runs
bash scripts/run_mode.sh uncontained my_uncontained build/my_runs
bash scripts/run_mode.sh warden      my_warden      build/my_runs
```

Real output from the author's run of `warden`:

```
   {"t_ns": 3031147238, "event": "containment_applied", "rc": 0, "containment_latency_ns": 30232860, "readback": {"policy": "SCHED_SPORADIC", "sched_priority": 50, "sched_ss_low_priority": 5, "sched_ss_max_repl": 5, "sched_ss_init_budget_ns": 3000000, "sched_ss_repl_period_ns": 10000000}}
   controller: releases=801 misses=5 (late=2, skipped=3) miss_rate=0.006 worst_lateness_ms=0.57
   robot: final_x=8.505798 overshoot=-0.144202 brake_t_s=4.003
```

and of `uncontained`:

```
   controller: releases=801 misses=500 (late=0, skipped=500) miss_rate=0.624
   robot: final_x=16.502059 overshoot=7.852059 brake_t_s=8.001
```

The key call is `apply_sporadic()` in `qnx/src/warden.c`: one `pthread_setschedparam(tid, SCHED_SPORADIC, &sp)` on another thread, then `pthread_getschedparam()` to read back what the kernel actually applied.

## Step 3: Run the suite and verify on the host

```bash
bash scripts/run_suite.sh 5          # 5 reps x 5 modes, interleaved, into data/runs/
```

```powershell
python -m pytest -q tests            # 25 passed
python tools/import_runs.py          # 25/25 runs verified; wrote data/runs/index.json
python tools/results_table.py
```

## Step 4: See it on the dashboard

```powershell
scripts\publish_dashboard.ps1                      # verify, then copy data/runs into dashboard/data
python -m http.server 8765 --directory dashboard   # open http://localhost:8765
```

Pick an `uncontained` run and press Play, then a `warden` run. To look at one of your own runs from step 2, drop its JSONL file on the page: it is shown as recorded and marked "not host-verified".

To convince yourself the verifier is real, copy a run to another folder, change one number in its last line, and run `python tools/import_runs.py <folder>`: it reports `MISMATCH` and names the field.

## Step 5: Break it on purpose

Try these on the target (`ssh qnx`, then `cd /data/home/root`). ThreadWarden refuses settings that could not give a meaningful run:

```
# ./threadwarden --mode=warden --duration-s=4 --inject-s=9
threadwarden: injection time must fall inside the run: Invalid argument
# ./threadwarden --mode=warden --ss-budget-ms=20
threadwarden: invalid sporadic parameters: Invalid argument
```
