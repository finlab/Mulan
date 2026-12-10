unit debug_allocator_leak;

// The debug allocator reports allocations that are still live when the process exits.
extern void* muc_rt_alloc(usize size, usize align);

int main() {
    // SAFETY: the test deliberately leaks one runtime allocation.
    unsafe {
        void* p = muc_rt_alloc(40, 8);
    }
    return 0;
}
