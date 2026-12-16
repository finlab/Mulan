// UCRT turns stdin/stdout/stderr into accessor macros over __acrt_iob_func;
    // there is no data symbol to bind.  Keep the C spelling as a function.
    public extern FILE* __acrt_iob_func(uint index);

    /// # Safety
    /// Returns the process-wide C stream handle; the caller follows C stdio rules.
    public unsafe FILE* stdin() {
        // SAFETY: the index is a constant UCRT stream id (0 = stdin).
        unsafe { return __acrt_iob_func(0); }
    }

    /// # Safety
    /// Returns the process-wide C stream handle; the caller follows C stdio rules.
    public unsafe FILE* stdout() {
        // SAFETY: the index is a constant UCRT stream id (1 = stdout).
        unsafe { return __acrt_iob_func(1); }
    }

    /// # Safety
    /// Returns the process-wide C stream handle; the caller follows C stdio rules.
    public unsafe FILE* stderr() {
        // SAFETY: the index is a constant UCRT stream id (2 = stderr).
        unsafe { return __acrt_iob_func(2); }
    }