// UCRT exposes errno through the accessor _errno(), not as a data symbol.
    public extern int* _errno();

    /// # Safety
    /// Returns the thread's errno slot for this CRT; assignment follows C rules.
    public unsafe int* errno_ptr() {
        // SAFETY: _errno() is the UCRT accessor for the current thread's errno.
        unsafe { return _errno(); }
    }