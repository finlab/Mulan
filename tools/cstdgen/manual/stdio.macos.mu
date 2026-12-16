// Darwin exposes stdin/stdout/stderr as __stdinp/__stdoutp/__stderrp data
    // symbols; the C headers wrap them in macros.  Keep a function spelling so the
    // API matches the Windows arm.
    public extern FILE* __stdinp;
    public extern FILE* __stdoutp;
    public extern FILE* __stderrp;

    /// # Safety
    /// Returns the process-wide C stream handle; the caller follows C stdio rules.
    public unsafe FILE* stdin() {
        // SAFETY: __stdinp is the libSystem stdin data symbol.
        unsafe { return __stdinp; }
    }

    /// # Safety
    /// Returns the process-wide C stream handle; the caller follows C stdio rules.
    public unsafe FILE* stdout() {
        // SAFETY: __stdoutp is the libSystem stdout data symbol.
        unsafe { return __stdoutp; }
    }

    /// # Safety
    /// Returns the process-wide C stream handle; the caller follows C stdio rules.
    public unsafe FILE* stderr() {
        // SAFETY: __stderrp is the libSystem stderr data symbol.
        unsafe { return __stderrp; }
    }