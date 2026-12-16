// glibc exposes errno through __errno_location(), not as a data symbol.
    public extern int* __errno_location();

    /// # Safety
    /// Returns the thread's errno slot for glibc; assignment follows C rules.
    public unsafe int* errno_ptr() {
        // SAFETY: __errno_location() is the glibc accessor for the current thread.
        unsafe { return __errno_location(); }
    }