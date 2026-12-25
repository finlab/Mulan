unit std_concurrent_core;

use std.concurrent;
use std.fiber;
use std.atomic;
use std.rc;

int main() {
    // ConcurrentStack core.
    {
        ConcurrentStack<int> stack = new ConcurrentStack<int>();
        if not stack.is_empty() or stack.length() != 0 { return 1; }
        if stack.pop().is_some() or stack.peek().is_some() { return 2; }
        stack.push(1);
        stack.push(2);
        stack.push(3);
        if stack.length() != 3 { return 3; }
        if stack.peek().unwrap_or(0) != 3 { return 4; }
        if stack.with_top(lambda (const ref int v) => v * 2).unwrap_or(0) != 6 { return 5; }
        if stack.pop().unwrap_or(0) != 3 { return 6; }
        if stack.pop().unwrap_or(0) != 2 { return 7; }
        if stack.pop().unwrap_or(0) != 1 { return 8; }
        if stack.pop().is_some() { return 9; }
        stack.push(4);
        stack.clear();
        if not stack.is_empty() { return 10; }
    }

    // ConcurrentMap core.
    {
        ConcurrentMap<String, int> map = new ConcurrentMap<String, int>();
        if not map.is_empty() or map.length() != 0 { return 11; }
        if map.insert("a", 1).is_some() { return 12; }
        if map.insert("a", 2).unwrap_or(0) != 1 { return 13; }
        if map.get("a").unwrap_or(0) != 2 { return 14; }
        if map.contains_key("a") == false { return 15; }
        if map.contains_key("missing") { return 16; }
        if not map.insert_new("b", 3) { return 17; }
        if map.insert_new("b", 4) { return 18; }
        if map.get("b").unwrap_or(0) != 3 { return 19; }
        if not map.get_or_insert("c", lambda () => 5) { return 20; }
        if map.get_or_insert("c", lambda () => 6) { return 21; }
        if map.get("c").unwrap_or(0) != 5 { return 22; }
        if map.with("b", lambda (const ref int v) => v + 1).unwrap_or(0) != 4 { return 23; }
        if map.with("missing", lambda (const ref int v) => v).is_some() { return 24; }
        if map.remove("b").unwrap_or(0) != 3 { return 25; }
        if map.remove("b").is_some() { return 26; }
        if map.length() != 2 { return 27; }
        if map.insert("c", 7).unwrap_or(0) != 5 { return 28; }
        if map.insert("d", 8).is_some() { return 29; }
        map.clear();
        if not map.is_empty() { return 30; }

        ConcurrentMap<int, int> seeded = ConcurrentMap<int, int>.with_seed(123ul);
        if not seeded.insert_new(1, 10) { return 31; }
        if seeded.get(1).unwrap_or(0) != 10 { return 32; }
        ConcurrentMap<int, int> sharded = ConcurrentMap<int, int>.with_shards(4);
        if not sharded.insert_new(2, 20) { return 33; }
        if sharded.get(2).unwrap_or(0) != 20 { return 34; }
        bool caught = false;
        try {
            ConcurrentMap<int, int> bad = ConcurrentMap<int, int>.with_shards(3);
        } catch (InvalidOperationException e) {
            caught = true;
        }
        if not caught { return 35; }
    }

    // ConcurrentSet core.
    {
        ConcurrentSet<String> set = new ConcurrentSet<String>();
        if not set.insert("x") { return 36; }
        if set.insert("x") { return 37; }
        if not set.contains("x") { return 38; }
        if set.contains("y") { return 39; }
        if set.length() != 1 { return 40; }
        if not set.remove("x") { return 41; }
        if set.remove("x") { return 42; }
        if not set.is_empty() { return 43; }
        set.insert("a");
        set.insert("b");
        Arc<Atomic<int>> count = Arc<Atomic<int>>(Atomic<int>(0));
        set.for_each(lambda [count] (const ref String key) => {
            count.value().fetch_add(1, MemoryOrder.Relaxed);
        });
        if count.value().load(MemoryOrder.Acquire) != 2 { return 44; }
        set.clear();
    }

    // Concurrent operations across FiberGroup.
    {
        ConcurrentMap<int, int> map = ConcurrentMap<int, int>.with_shards(4);
        ConcurrentStack<int> stack = new ConcurrentStack<int>();
        ConcurrentSet<int> set = new ConcurrentSet<int>();
        FiberGroup group = new FiberGroup();
        int task = 0;
        while task < 4 {
            group.spawn(lambda [map, stack, set, task] () => {
                int i = 0;
                while i < 200 {
                    int key = task * 1000 + i;
                    if not map.insert_new(key, key) { throw InvalidOperationException(); }
                    if not set.insert(key) { throw InvalidOperationException(); }
                    stack.push(key);
                    i += 1;
                }
            });
            task += 1;
        }
        if group.join().is_err() { return 45; }
        if map.length() != 800 { return 46; }
        if set.length() != 800 { return 47; }
        if stack.length() != 800 { return 48; }
        int sum_keys = 0;
        map.for_each(lambda [ref sum_keys] (const ref int key, const ref int value) => {
            sum_keys += value;
        });
        int sum_stack = 0;
        int i = 0;
        while i < 800 {
            sum_stack += stack.pop().unwrap_or(0);
            i += 1;
        }
        if sum_keys != sum_stack { return 49; }
        // 4 tasks * sum(0..199) + 1000 * (0+1+2+3) * 200 = 4*19900 + 6000*200? compute direct.
        int expected = 0;
        task = 0;
        while task < 4 {
            i = 0;
            while i < 200 {
                expected += task * 1000 + i;
                i += 1;
            }
            task += 1;
        }
        if sum_keys != expected { return 50; }
    }

    return 0;
}
