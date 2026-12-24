unit shared_thread_lock;

use std.thread;

shared class Counter {
private:
    int n;
public:
    Counter(int x) { n = x; }
    void inc() { lock { n += 1; } }
    void inc_twice() { lock { inc(); } }
    int get() const { lock { return n; } }
}

int main() {
    Counter c = new Counter(0);
    JoinHandle<int> first = spawn(lambda [c] () => {
        int i = 0;
        while i < 500 {
            c.inc();
            if i % 50 == 0 { c.inc_twice(); }
            i += 1;
        }
        return 0;
    });
    JoinHandle<int> second = spawn(lambda [c] () => {
        int i = 0;
        while i < 500 {
            c.inc();
            if i % 50 == 0 { c.inc_twice(); }
            i += 1;
        }
        return 0;
    });
    int i = 0;
    while i < 500 {
        c.inc();
        i += 1;
    }
    Result<int, JoinError> first_result = first.join();
    if first_result.is_err() { return 1; }
    Result<int, JoinError> second_result = second.join();
    if second_result.is_err() { return 2; }
    // Each worker: 500 increments + 10 reentrant lock{} increments; main: 500.
    if c.get() != 1520 { return 3; }
    return 0;
}
