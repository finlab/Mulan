unit para_exception_multi;

use std.atomic;

unsafe int created;
unsafe int dropped;

void note_created() {
    // SAFETY: test-driver counter shared across task boundaries; atomic access only.
    unsafe { atomic_fetch_add<int>(&created, 1, MemoryOrder.Relaxed); }
}

void note_dropped() {
    // SAFETY: test-driver counter shared across task boundaries; atomic access only.
    unsafe { atomic_fetch_add<int>(&dropped, 1, MemoryOrder.Relaxed); }
}

int created_count() {
    // SAFETY: test-driver counter; acquire load after join.
    unsafe { return atomic_load<int>(&created, MemoryOrder.Acquire); }
}

int dropped_count() {
    // SAFETY: test-driver counter; acquire load after join.
    unsafe { return atomic_load<int>(&dropped, MemoryOrder.Acquire); }
}

const class Boom : Exception {
public:
    public Boom() {
        note_created();
    }
    ~Boom() {
        note_dropped();
    }
}

int throw_one() {
    throw new Boom();
    return 0;
}

int main() {
    // Two sections throw; para rethrows the first in section order and releases the other
    // boundary record (both exception objects must run their destructor).
    bool caught = false;
    try {
        para {
            { throw new Boom(); }
            { throw new Boom(); }
            { int x = 1; }
        }
    } catch (Exception e) {
        caught = true;
    }
    if not caught { return 1; }
    if created_count() != 2 { return 2; }
    if dropped_count() != 2 { return 3; }

    // Single exception expression form: result is not produced and the payload is released.
    {
        bool expression_caught = false;
        try {
            int[1] values = para { { throw_one() } };
            if values[0] == 0 { return 4; }
        } catch (Exception e) {
            expression_caught = true;
        }
        if not expression_caught { return 5; }
    }
    if created_count() != 3 { return 6; }
    if dropped_count() != 3 { return 7; }
    return 0;
}
