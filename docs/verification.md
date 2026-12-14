# Verification

## What runs

| Check | Command | What it verifies |
|-------|---------|------------------|
| Unit, allocation, and integration tests | `ctest --preset gcc` (also `clang`, `gcc-san`, `clang-san`) | Single-replica host contract, zero post-`Open`/post-construct allocations (`vsr_allocation_test`), formats, journal, and a three-replica TCP/file cluster. |
| Simulation | `./build/gcc/sim/vsr_sim <first seed> <seed count> <replicas> [chaos ticks] [clients] [--trace]` | Safety under injected faults and liveness after faults stop. Use `--trace` with one seed to inspect event-by-event output. |
| Mutation check | `python3 tools/mutation_check.py` | Every known protocol defect in `tools/mutation_check.py` makes the simulator fail within 300 seeds. |
| TLA+ model | `./spec/run.sh` | View-change and join safety across bounded interleavings. |
| Fuzzing | `-DVSR_BUILD_FUZZ=ON` with Clang, target `vsr_decode_fuzz` | Untrusted network bytes cannot crash the decoders. |

## The simulator

`sim/simulation.cpp` runs the production `Replica` under a deterministic
network, storage, and clock. To test a host `StateMachine` under the same faults
and checks, link `vsr_sim_lib` and follow `sim/include/vsr/sim/simulation.hpp`
(example: `SumApplication` in `tests/simulation_test.cpp`).

## Mutation check

`tools/mutation_check.py` injects each known defect and verifies that `vsr_sim`
fails. Two defects are intentionally absent because a second barrier covers each
of them:

- A snapshot install that does not erase the slot after the checkpoint: old
  entries cannot link to the new checkpoint through the hash chain.
- A primary that does not check the log for an in-progress request: the request
  enters the log twice, and the client table prevents a second execution at
  commit.

## The TLA+ model

`spec/Vsr.tla` models durable `view`/`log_view`, unsynced suffix loss, restarts,
and join/view-change copy. See `spec/README.md` for bounds, invariants, and
recorded TLC results.

## Known gaps

- The simulator isolates at most one replica; it has no asymmetric cuts and no
  two-group split.
- Each replica clock has a fixed offset; there is no clock drift or jump.
- Fault rates are equal across seeds (no swarm testing).
- The liveness check runs with all replicas up; no run leaves a minority down
  after faults stop.
- The simulator does not inject disk corruption (not in version 1).
- The TCP runner and client have single-machine integration tests only (no
  Jepsen-style real network/disk fault injection).
- The nightly soak runs for one hour on four cores by default. For longer runs,
  dispatch `Nightly soak` with custom inputs.

## AlmaLinux CI

PR and soak jobs are defined in `.github/workflows/ci.yml`,
`.github/workflows/nightly-soak.yml`, and `.github/scripts/`.

- A failed fresh seed in CI or soak is a real defect: add it to the tests.
- The manual `CI` workflow can also test AlmaLinux 9 (`include_almalinux_9`).
- Prepared container images are tagged from the Dockerfile and toolchain script
  content (`.github/scripts/almalinux-image.sh`). To rebuild a prepared image
  after an upstream package update, remove that image from the runner account
  before the next run.
- Omarchy hosts one dedicated `libvsr` runner slot under `gha-runner` alongside
  the `triangulator` slots (rootless Podman via the runner account's `docker`
  wrapper, at most two compiler processes per build on the shared six-CPU host).
  Register the slot with:

```sh
gh api -X POST repos/breakbadsp/libvsr/actions/runners/registration-token --jq .token | sudo bash .github/scripts/self-hosted-runner-setup.sh
```
