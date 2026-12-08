// generated/cstdgen template — C scalar and opaque types shared by cstd units.
// This unit is the single owner of the C type vocabulary; cstd units do not
// reference std.ctypes (that unit was a draft and is not part of the raw layer).
public unit;

use std.comptime;

// ---- C scalar types -------------------------------------------------------
public type size_t = usize;
public type ptrdiff_t = isize;
public type ssize_t = isize;

#if target_os == TargetOS.Windows {
    public type wchar_t = ushort;
    public type wint_t = ushort;
    public type clock_t = int;
    public type fpos_t = long;
}
#elif target_os == TargetOS.MacOS {
    public type wchar_t = int;
    public type wint_t = int;
    public type clock_t = long;
    public type fpos_t = long;
}
#else {
    public type wchar_t = int;
    public type wint_t = uint;
    public type clock_t = long;
    align(8) struct fpos_t { public byte[16] data; }
}

public type time_t = long;

// ---- C aggregate types ----------------------------------------------------
public struct FILE {}

#if target_os == TargetOS.Windows {
    public struct tm {
        public int tm_sec;
        public int tm_min;
        public int tm_hour;
        public int tm_mday;
        public int tm_mon;
        public int tm_year;
        public int tm_wday;
        public int tm_yday;
        public int tm_isdst;
    }
}
#else {
    // glibc/macOS append tm_gmtoff and tm_zone; the C99 fields keep offsets 0..32.
    align(8) struct tm {
        public int tm_sec;
        public int tm_min;
        public int tm_hour;
        public int tm_mday;
        public int tm_mon;
        public int tm_year;
        public int tm_wday;
        public int tm_yday;
        public int tm_isdst;
        private byte[20] _reserved;
    }
}

public struct lconv {
    public char* decimal_point;
    public char* thousands_sep;
    public char* grouping;
    public char* int_curr_symbol;
    public char* currency_symbol;
    public char* mon_decimal_point;
    public char* mon_thousands_sep;
    public char* mon_grouping;
    public char* positive_sign;
    public char* negative_sign;
    public char int_frac_digits;
    public char frac_digits;
    public char p_cs_precedes;
    public char p_sep_by_space;
    public char n_cs_precedes;
    public char n_sep_by_space;
    public char p_sign_posn;
    public char n_sign_posn;
}

public struct div_t {
    public int quot;
    public int rem;
}

#if target_os == TargetOS.Windows {
    public struct ldiv_t {
        public int quot;
        public int rem;
    }
}
#else {
    public struct ldiv_t {
        public long quot;
        public long rem;
    }
}

public struct lldiv_t {
    public long quot;
    public long rem;
}

public struct imaxdiv_t {
    public long quot;
    public long rem;
}

#if target_os == TargetOS.Windows {
    public type wctype_t = ushort;
    public type wctrans_t = ushort;
    public type fexcept_t = uint;
    public type sig_atomic_t = int;
    align(4) struct mbstate_t { public byte[8] data; }
    align(4) struct fenv_t { public byte[8] data; }
    align(16) struct jmp_buf { public byte[256] data; }
}
#else {
    public type wctype_t = ulong;
    public type wctrans_t = ulong;
    public type fexcept_t = ushort;
    public type sig_atomic_t = int;
    align(4) struct mbstate_t { public byte[8] data; }
    align(4) struct fenv_t { public byte[32] data; }
    align(8) struct jmp_buf { public byte[200] data; }
}

public type signal_handler = (int) => void;