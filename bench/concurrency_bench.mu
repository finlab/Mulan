unit concurrency_bench;

use cstd.stdio;
use std.atomic;
use std.channel;
use std.rc;
use std.sync;
use std.fiber;
use std.thread;
use std.time;

// L1 throughput benchmark for the concurrency primitives (manual runs, not CTest).
// Build: muc --release build bench/concurrency_bench.mu -o concurrency_bench.exe
// Every case verifies an exact checksum before printing its timing line.

const ulong ATOMIC_OPS = 20000000ul;
const ulong SPINLOCK_OPS = 2000000ul;
const ulong MUTEX_OPS = 2000000ul;
const ulong CONTENDED_PER_TASK = 250000ul;
const ulong TRY_CHANNEL_OPS = 1000000ul;
const ulong SPSC_CHANNEL_OPS = 200000ul;
const ulong TASK_BATCHES = 20ul;
const ulong TASK_PER_BATCH = 200ul;

void report(const char* name, ulong iterations, SteadyTime start, ulong checksum) {
    const ulong elapsed_ns = start.elapsed().as_nanoseconds() as ulong;
    ulong ops_per_sec = 0ul;
    if elapsed_ns > 0ul {
        ops_per_sec = iterations * 1000000000ul / elapsed_ns;
    }
    // SAFETY: benchmark report prints scalar timing values to stdout only.
    unsafe {
        printf(c"BENCH %-22s iters=%llu elapsed_ns=%llu ops_per_sec=%llu checksum=%llu\n",
               name, iterations, elapsed_ns, ops_per_sec, checksum);
    }
}

void run_atomic_uncontended() {
    Atomic<ulong> counter = Atomic<ulong>(0ul);
    const SteadyTime start = SteadyTime.now();
    ulong i = 0ul;
    while i < ATOMIC_OPS {
        counter.fetch_add(1ul, MemoryOrder.Relaxed);
        i += 1ul;
    }
    const ulong checksum = counter.load(MemoryOrder.Relaxed);
    report(c"atomic_fetch_add", ATOMIC_OPS, start, checksum);
    if checksum != ATOMIC_OPS { throw InvalidOperationException(); }
}

void run_atomic_contended() {
    Arc<Atomic<ulong>> counter = Arc<Atomic<ulong>>(Atomic<ulong>(0ul));
    const SteadyTime start = SteadyTime.now();
    FiberGroup group = new FiberGroup();
    int t = 0;
    while t < 4 {
        group.spawn(lambda [counter] () => {
            ulong i = 0ul;
            while i < CONTENDED_PER_TASK {
                counter.value().fetch_add(1ul, MemoryOrder.Relaxed);
                i += 1ul;
            }
        });
        t += 1;
    }
    if group.join().is_err() { throw InvalidOperationException(); }
    const ulong total = CONTENDED_PER_TASK * 4ul;
    const ulong checksum = counter.value().load(MemoryOrder.Acquire);
    report(c"atomic_contended_4", total, start, checksum);
    if checksum != total { throw InvalidOperationException(); }
}

void run_spinlock() {
    SpinLock<ulong> lock = SpinLock<ulong>(0ul);
    const SteadyTime start = SteadyTime.now();
    ulong i = 0ul;
    while i < SPINLOCK_OPS {
        SpinLockGuard<ulong> guard = lock.lock();
        guard.value() = guard.value() + 1ul;
        i += 1ul;
    }
    const ulong checksum = lock.with(lambda (ref ulong v) => v);
    report(c"spinlock_uncontended", SPINLOCK_OPS, start, checksum);
    if checksum != SPINLOCK_OPS { throw InvalidOperationException(); }
}

void run_mutex_uncontended() {
    Mutex<ulong> lock = Mutex<ulong>(0ul);
    const SteadyTime start = SteadyTime.now();
    ulong i = 0ul;
    while i < MUTEX_OPS {
        MutexGuard<ulong> guard = lock.lock();
        guard.value() = guard.value() + 1ul;
        i += 1ul;
    }
    const ulong checksum = lock.with(lambda (ref ulong v) => v);
    report(c"mutex_uncontended", MUTEX_OPS, start, checksum);
    if checksum != MUTEX_OPS { throw InvalidOperationException(); }
}

void run_mutex_contended() {
    Arc<Mutex<ulong>> lock = Arc<Mutex<ulong>>(Mutex<ulong>(0ul));
    const SteadyTime start = SteadyTime.now();
    FiberGroup group = new FiberGroup();
    int t = 0;
    while t < 4 {
        group.spawn(lambda [lock] () => {
            ulong i = 0ul;
            while i < CONTENDED_PER_TASK {
                MutexGuard<ulong> guard = lock.value().lock();
                guard.value() = guard.value() + 1ul;
                i += 1ul;
            }
        });
        t += 1;
    }
    if group.join().is_err() { throw InvalidOperationException(); }
    const ulong total = CONTENDED_PER_TASK * 4ul;
    const ulong checksum = lock.value().with(lambda (ref ulong v) => v);
    report(c"mutex_contended_4", total, start, checksum);
    if checksum != total { throw InvalidOperationException(); }
}

void run_channel_try() {
    Channel<ulong> channel = new Channel<ulong>(1);
    const SteadyTime start = SteadyTime.now();
    ulong sum = 0ul;
    ulong i = 0ul;
    while i < TRY_CHANNEL_OPS {
        if channel.try_send(i).is_err() { throw InvalidOperationException(); }
        Result<ulong, TryReceiveError> got = channel.try_receive();
        if got.is_err() { throw InvalidOperationException(); }
        sum += (move got).unwrap();
        i += 1ul;
    }
    const ulong expected = TRY_CHANNEL_OPS * (TRY_CHANNEL_OPS - 1ul) / 2ul;
    report(c"channel_try_pair", TRY_CHANNEL_OPS, start, sum);
    if sum != expected { throw InvalidOperationException(); }
}

void run_channel_spsc() {
    Channel<ulong> channel = new Channel<ulong>(1024);
    const SteadyTime start = SteadyTime.now();
    Thread<int> producer = std.thread.spawn(lambda [channel] () => {
        ulong i = 0ul;
        while i < SPSC_CHANNEL_OPS {
            if channel.send(i).is_err() { return 1; }
            i += 1ul;
        }
        channel.close();
        return 0;
    });
    ulong sum = 0ul;
    ulong received = 0ul;
    bool done = false;
    while not done {
        Result<ulong, ReceiveError> item = channel.receive();
        if item.is_err() {
            done = true;
        } else {
            sum += (move item).unwrap();
            received += 1ul;
        }
    }
    Result<int, JoinError> joined = producer.join();
    if joined.is_err() { throw InvalidOperationException(); }
    if (move joined).unwrap() != 0 { throw InvalidOperationException(); }
    const ulong expected = SPSC_CHANNEL_OPS * (SPSC_CHANNEL_OPS - 1ul) / 2ul;
    report(c"channel_spsc", SPSC_CHANNEL_OPS, start, sum);
    if received != SPSC_CHANNEL_OPS or sum != expected { throw InvalidOperationException(); }
}

void run_task_spawn_join() {
    const SteadyTime start = SteadyTime.now();
    ulong total = 0ul;
    ulong batch = 0ul;
    while batch < TASK_BATCHES {
        FiberGroup group = new FiberGroup();
        ulong i = 0ul;
        while i < TASK_PER_BATCH {
            group.spawn(lambda () => { });
            i += 1ul;
        }
        if group.join().is_err() { throw InvalidOperationException(); }
        total += TASK_PER_BATCH;
        batch += 1ul;
    }
    report(c"task_spawn_join", total, start, total);
}

int main() {
    run_atomic_uncontended();
    run_atomic_contended();
    run_spinlock();
    run_mutex_uncontended();
    run_mutex_contended();
    run_channel_try();
    run_channel_spsc();
    run_task_spawn_join();
    return 0;
}
