# Building and running bolusguard

Target: **QNX SDP 8.0**. Runs on an x86_64 QEMU guest built with `mkqnximage` (section 3). The same
sources cross-build for aarch64le (`cmake/qcc/aarch64le.cmake`, for a Raspberry Pi 5 class board). Toolchain: `qcc`/`q++` (GCC 12 in SDP 8.0) through
CMake toolchain files in `cmake/`. Host for tests: Linux, GCC 15, CMake 3.16+, SDL2 for the console.

## 1. Host build and tests (works now)

    cmake -B build -S . && cmake --build build --parallel    # add -DCMAKE_PREFIX_PATH=... if SDL2 is elsewhere
    (cd build && ctest -R 'unit|sim/')                      # unit tests and simulator scenarios, under a second
    (cd build && ctest -j4)                                 # all 47; the e2e ones start real processes (~7 min)

Results to reproduce: `tools/run_eval.sh build` (writes `eval/sweep.json`, `eval/scenarios-sim.txt`) and
`tools/latency_host.sh build eval/latency-host.json` (Linux numbers, not QNX).

Run one scenario with the real processes and keep the logs:

    ./build/bg-e2e --bin build --data data --keep scenarios/S07-crash-loop.scn

Add `--screen yes` for the pump screen of every refusal and alarm, and `--board yes` for the recall-board row
(bg-sim takes `--screen` and `--board`). In the VM, `sh /data/bg/tools/recall_board_qnx.sh` runs the whole board.

The dose-number fuzz (README, "Dose-number fuzz"): `./build/bg-fuzz --data data --n 100000`. In the VM, as
qnxuser: `cd /data/bg; bin/bg-fuzz --data data --n 100000` (`--group doses` or `--group malformed` for one half).
The same seed prints the same report on both; `results/qemu/edge/dose-fuzz.log` is the VM run.

Console:

    ./build/bgconsole --sim scenarios/S12-real-hypo-suspend.scn --data data --play 40   # window
    ./build/bgconsole --sim scenarios/S08-motor-overdelivery.scn --data data --shot out.png --at 60
    ./build/bgconsole --run /tmp/bg-e2e-XXXX                                            # live, beside bg-e2e --keep

Data: `data/replay/` is committed. To rebuild it from the source archive: `tools/fetch_data.sh`
(needs Python with pandas, xlrd, openpyxl).

## 2. QNX build (done 2026-11-14: qcc 12.2.0, SDP 8.0 Build 141, 0 warnings both targets)

    . ~/qnx800/qnxsdp-env.sh            # puts qcc on PATH and sets QNX_HOST / QNX_TARGET
    for arch in x86_64 aarch64le; do    # aarch64le is the Pi 5 class build
      cmake -S . -B out/nto-$arch -DCMAKE_TOOLCHAIN_FILE=cmake/qcc/$arch.cmake -DBG_BUILD_CONSOLE=OFF
      cmake --build out/nto-$arch --parallel
    done

Two controller binaries come out of one source: `dosectl` (deployed by slm; the scenario fault hooks, the
S07 crash-loop counter file and the S15 report file are compiled out, `strings` finds no state-file name in
it) and `dosectl-test` (`-DBG_FAULT_HOOKS`, run only by `bg-e2e`). See docs/RUNTIME-PATHS.md for every
path a component touches at runtime.

The QNX build links `libslog2` and `libsecpol` from the SDP. For `bgconsole`, prepare an apk
sysroot with `sdl2-compat` (codelab "Cross-compile for QNX Using Open Source Packages") and pass it with
`-DCMAKE_PREFIX_PATH`.

## 3. Run on the target (secure QEMU image)

One command takes a QNX build to every on-target result. Pick an empty directory for the VM, a free
host port and an ssh key pair; nothing else depends on a particular machine.

    # BG_VM_DIR: an empty directory for the image and its pidfile
    # BG_VM_PORT: a free host port for the guest's sshd
    # BG_KEY: a private key; its .pub is installed for root and qnxuser
    . ~/qnx800/qnxsdp-env.sh
    BG_VM_DIR=$HOME/bg-qemu BG_VM_PORT=8022 BG_KEY=$HOME/bg-qemu/bg_id \
      OUT=$PWD/results/qemu/mine bash tools/demo_all_host.sh
    kill "$(cat $HOME/vm/bolusguard/output/qemu.pid)"    # stops the guest afterwards

`tools/demo_all_host.sh` runs these steps; each is also a script of its own:

| Step | Script | What it does |
|---|---|---|
| Image | `tools/make_secure_image_host.sh` | `mkqnximage` for an x86_64 QEMU guest with `--secpol=secure --policy=system/secpol/bolusguard.pol`, then `procnto -P 21` through `mkifs` into `output/ifs-cap.bin`. The stack goes into `/data/bg` (binaries, profiles, replay data, both slm configs) and `post_start` runs slm with `system/slm/bolusguard.xml` at boot |
| Boot | `tools/boot_secure_host.sh` | QEMU/KVM, 2 vCPUs, 1 GB, the image's own raw disk |
| Boot stack | (inline) | `pidin` of slm, pumpd, bolusguard, cgmfeed, dosectl, bgwatch with uid and priority; `bgprobe status` |
| Login probes | (inline) | as qnxuser: `/etc/shadow`, write and read of `/dev/pump0`, `bgload` at FIFO 63/21/20, `on -p 30` |
| Scenarios | `tools/run_scenarios_host.sh` | stops the boot stack, then every `scenarios/*.scn` with real typed, non-root processes, `bg-e2e` inside the test type `bg_harness_t`; a run passes only with rc 0 and no leftover process |
| Supervision | `tools/demo_supervise_host.sh` | starts `system/slm/bolusguard-replay.xml` (the same processes on a 600x replay of the S18 day), kills bolusguard, freezes dosectl three times (twice inside a qnxuser 4 x FIFO 19 storm), shows the crash-loop vetoes and the acknowledgement |

Two slm configs: `bolusguard.xml` is the product (real time, no scenario, no speed option) and is
what the image starts at boot; `bolusguard-replay.xml` is the demo day at 600x, started on request by
`tools/demo_start_qnx.sh`. `BG_TEST_KIT=0` builds an image with only the product binaries.

### CI style: build, boot, test, ablate in one command

    . ~/qnx800/qnxsdp-env.sh
    BG_VM_DIR=$HOME/bg-qemu BG_VM_PORT=8022 BG_KEY=$HOME/bg-qemu/bg_id \
      OUT=$PWD/results/qemu/ci bash tools/ci_qnx_host.sh; echo "exit $?"

`tools/ci_qnx_host.sh` builds both qcc targets, runs `demo_all_host.sh`, copies the test-only ablation
binaries to `/data/bg/ab` on the guest, runs the recall board (shipped, then with `bolusguard-ablated`),
`ab_perm_host.sh`, `ab_supervision_host.sh`, `ab_slm_repeat_host.sh`, `ab_prio_host.sh`,
`ab_pulse_host.sh`, and last `ab_cap_host.sh`, which reboots the same image without `procnto -P 21`
(`BG_IFS=ifs.bin`) and with it. It writes `verdict.txt` (one PASS/FAIL line per check), stops the VM by its
pidfile and exits with the number of failed checks. A check fails if the shipped build misbehaves, and
also if an ablated build does not show the failure its claim predicts. The ablation binaries are built
for QNX only and are never in the image.

**A pump stop at the boot check is the stall watchdog, by design.** pumpd runs a 5 ms motor tick at
FIFO 55 and a watchdog thread at FIFO 100 that stops the motor if the tick is silent for more than 20 ms.
The stop latches (`dead-man TRIPPED`, bolusguard alarm 0x48, delivery locked until a clinician
acknowledges) because a pump cannot tell a stalled driver from a broken one. In the QEMU guest the only
thing that can silence the tick at boot is the host: with the host CPUs oversubscribed, a vCPU gets
descheduled for 25-70 ms. Measured (`results/qemu/first/boot-latch-under-host-load.log`): with 24 busy loops
on the 22-core host, 3 of 4 boots latched, each a stall-watchdog stop ("motor tick silent for 25 ms") 5-7 s
after pumpd started, after the normal start order (pumpd, bolusguard attached, controller, basal) had
finished, and on a second boot as much as a first; idle or lightly loaded, 0 of 5 boots latched
(`cold-boots-clean.log`: 3 fresh images, RUNNING, worst tick gap 6 ms). It is not a start-order race. Run
the CI on a host with spare cores; `boot-stack.log` prints the host load and the pumpd stop line, and the
CI's boot check fails if a stop was latched.

To try a code change without rebuilding the image: `bash tools/stage_qnx_host.sh` copies a fresh build
onto the running guest.

The policy's stock-service rules (console, pipe, io-sock, dhcpcd, io-usb, login types) were recorded
with secpolgenerate on a `--secpol=develop` boot of the same layout and merged by hand with the app,
slm and harness rules. `bg_harness_t` is a test-only type.

## 4. Earlier runs

`results/qemu/<run>/` keeps the raw logs of every earlier on-target run, including the ones that failed
before a fix. The scripts that produced them, for images that no longer exist (HAM, older policy
files), are in `tools/history/`; each says so in its header. The current scripts are the ones in
`tools/` above.

Latency on the target was measured with tracelogger user events (`tools/history/latency_qnx.sh`,
`tools/verdict_latency_trace.py`; logs in `results/qemu/r3/`).
