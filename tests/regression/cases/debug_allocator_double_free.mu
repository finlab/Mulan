unit debug_allocator_double_free;

// The debug allocator quarantines freed payloads, so a second free must be reported instead
// of silently handing the same memory back to the C allocator.
extern void* muc_rt_alloc(usize size, usize align);
extern void muc_rt_free(void* p);

int main() {
    // SAFETY: the test deliberately frees the same runtime allocation twice.
    unsafe {
        void* p = muc_rt_alloc(16, 8);
        muc_rt_free(p);
        muc_rt_free(p);
    }
    return 0;
}
