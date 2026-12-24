# Benchmarks (manual, not CTest)

Host measurements for the concurrency runtime and standard library. These are L1 evidence
inputs for reports (see the agents repository); they are not golden tests and the CLI is not
part of the test suite.

## `concurrency_bench.mu`

Measures `std.atomic`, `std.sync`, `std.channel`, `std.task`, and `std.thread` primitives.
Each case verifies an exact checksum before printing one `BENCH name ...` line and exits
non-zero on a mismatch.

```powershell
muc --release build bench/concurrency_bench.mu -o concurrency_bench.exe
./concurrency_bench.exe
```

Cases (fixed iteration counts are constants at the top of the file):

| case | workload |
|---|---|
| `atomic_fetch_add` | single-thread `Atomic<ulong>.fetch_add(Relaxed)` |
| `atomic_contended_4` | four `TaskGroup` tasks increment one `Arc<Atomic<ulong>>` |
| `spinlock_uncontended` | single-thread `SpinLock` lock/unlock |
| `mutex_uncontended` | single-thread `Mutex` lock/unlock |
| `mutex_contended_4` | four `TaskGroup` tasks lock one `Arc<Mutex<ulong>>` |
| `channel_try_pair` | single-thread `try_send`/`try_receive` pair on capacity 1 |
| `channel_spsc` | one `std.thread` producer + main consumer over a capacity-1024 channel |
| `task_spawn_join` | repeated `TaskGroup` batches of empty tasks |

Run the binary at least five times and report median/min/max. Compare only with the same
toolchain, flags, profile, and target; do not use these numbers as golden output.

## `task_runtime_bench.c`

Standalone C runtime benchmark for task spawn/release/join and stack commit memory.

Windows UCRT64:

```powershell
cc -O2 -I runtime/task bench/task_runtime_bench.c runtime/task/muc_task.c `
  runtime/task/muc_context_x86_64.S -lpsapi -o task_bench.exe
./task_bench.exe [tasks] [carriers] [stack_bytes]
```

On non-Windows drop `-lpsapi`; the commit fields print `0`. Defaults are
`tasks=100000 carriers=4 stack_bytes=16384`.

The output prints `spawn=`, `release=`, `join=`, `total=` milliseconds plus
`commit_before_kb`, `commit_spawned_kb`, `commit_finished_kb`, and `commit_per_task_kb`
(committed private bytes divided by parked tasks, measured while all tasks wait in the
runtime semaphore). Use a small task count (for example `2000`) for stack memory sweeps at
`16 KiB`, `64 KiB`, and `256 KiB`; large task counts with the default 16 KiB stack exercise
spawn/join throughput.
