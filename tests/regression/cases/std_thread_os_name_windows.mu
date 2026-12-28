unit std_thread_os_name_windows;

use cstd.stdio;
use std.thread;

extern void* GetCurrentThread();
extern int GetThreadDescription(void* thread, ushort** description);
extern void* LocalFree(void* memory);

// Reads the current thread's OS description and requires it to be exactly `expected`
// UTF-16 units followed by a single NUL terminator.
int check_description(int[] expected) {
    ushort* description = null;
    int hr = 0;
    // SAFETY: GetCurrentThread returns a pseudo handle; description is an out pointer.
    unsafe { hr = GetThreadDescription(GetCurrentThread(), &description); }
    if hr < 0 or description == null { return 0; }
    const int n = expected.length() as int;
    if n <= 0 { return 0; }
    bool ok = true;
    int i = 0;
    // SAFETY: description points to the buffer returned by GetThreadDescription.
    unsafe {
        while i < n {
            const int got = description[i] as int;
            if got == 0 or got != expected[i] {
                ok = false;
                break;
            }
            i += 1;
        }
        if ok and (description[n] as int) != 0 { ok = false; }
    }
    // SAFETY: GetThreadDescription returned a LocalAlloc'd buffer.
    unsafe { LocalFree(description as void*); }
    if ok { return 1; }
    return 0;
}

int main() {
    // SAFETY: the test drives the Windows thread-description API and writes stdout only.
    unsafe {
        {
            ThreadOptions opts = ThreadOptions("😀", 0);
            Thread<int> t = std.thread.spawn<int>(opts,
                lambda () => check_description([55357, 56832]));
            Result<int, JoinError> r = t.join();
            if r.is_err() {
                puts(c"emoji join error");
                return 1;
            }
            if (move r).unwrap() != 1 {
                puts(c"emoji name mismatch");
                return 1;
            }
        }
        {
            ThreadOptions opts = ThreadOptions("线程α", 0);
            Thread<int> t = std.thread.spawn<int>(opts,
                lambda () => check_description([32447, 31243, 945]));
            Result<int, JoinError> r = t.join();
            if r.is_err() {
                puts(c"unicode join error");
                return 2;
            }
            if (move r).unwrap() != 1 {
                puts(c"unicode name mismatch");
                return 2;
            }
        }
        {
            ThreadOptions opts = ThreadOptions("thread-name-0123456789", 0);
            Thread<int> t = std.thread.spawn<int>(opts, lambda () => check_description(
                [116, 104, 114, 101, 97, 100, 45, 110, 97, 109, 101, 45,
                 48, 49, 50, 51, 52, 53, 54, 55, 56, 57]));
            Result<int, JoinError> r = t.join();
            if r.is_err() {
                puts(c"ascii join error");
                return 3;
            }
            if (move r).unwrap() != 1 {
                puts(c"ascii name mismatch");
                return 3;
            }
        }
        puts(c"thread names ok");
    }
    return 0;
}
