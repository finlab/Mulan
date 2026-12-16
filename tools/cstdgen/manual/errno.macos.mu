// Darwin exposes errno through __error(), not as a data symbol.
    public extern int* __error();

    /// # Safety
    /// Returns the thread's errno slot for libSystem; assignment follows C rules.
    public unsafe int* errno_ptr() {
        // SAFETY: __error() is the Darwin accessor for the current thread.
        unsafe { return __error(); }
    }