unit shared_lock_no_yield;

extern void muc_task_yield();

shared class Guarded {
public:
    void yield_inside_lock() {
        lock {
            // SAFETY: the test deliberately yields while holding a shared-class lock.
            unsafe { muc_task_yield(); }
        }
    }
}

int main() {
    int[1] a = [1];
    int[] keep = para for x in a { x };
    if keep.length() != 1 { return 1; }
    Guarded g = new Guarded();
    g.yield_inside_lock();
    return 0;
}
