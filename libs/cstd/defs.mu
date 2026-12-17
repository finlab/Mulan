public unit;

use std.comptime;

public type size_t = usize;
public type ptrdiff_t = isize;
public type ssize_t = isize;
public type time_t = long;
public type sig_atomic_t = int;
public struct FILE { public byte opaque; }
public struct div_t {
    public int quot;
    public int rem;
}
public struct lldiv_t {
    public long quot;
    public long rem;
}
public struct imaxdiv_t {
    public long quot;
    public long rem;
}
public type signal_handler = unsafe (int) => void;

#if target_os == TargetOS.Windows and target_arch == TargetArch.X86_64 {
    public type wchar_t = ushort;
    public type wint_t = ushort;
    public type clock_t = int;
    public type wctype_t = ushort;
    public type wctrans_t = ushort;
    public align(8) struct fpos_t { public byte[8] data; }
    public align(4) struct mbstate_t { public byte[8] data; }
    public align(4) struct fenv_t { public byte[8] data; }
    public align(4) struct fexcept_t { public byte[4] data; }
    public align(16) struct jmp_buf { public byte[256] data; }
    public align(4) struct tm {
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
    public align(8) struct lconv {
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
        private byte[64] _reserved;
    }
    public struct ldiv_t {
        public int quot;
        public int rem;
    }
}
#elif target_os == TargetOS.Linux {
    public type wint_t = uint;
    public type clock_t = long;
    public type wctype_t = ulong;
    public type wctrans_t = ulong;
    public align(8) struct fpos_t { public byte[16] data; }
    public align(4) struct mbstate_t { public byte[8] data; }
    public align(8) struct tm {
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
    public align(8) struct lconv {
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
        private byte[8] _reserved;
    }
    public struct ldiv_t {
        public long quot;
        public long rem;
    }
    #if target_arch == TargetArch.X86_64 {
        public type wchar_t = int;
        public align(4) struct fenv_t { public byte[32] data; }
        public align(2) struct fexcept_t { public byte[2] data; }
        public align(8) struct jmp_buf { public byte[200] data; }
    }
    #elif target_arch == TargetArch.AArch64 {
        public type wchar_t = uint;
        public align(4) struct fenv_t { public byte[8] data; }
        public align(4) struct fexcept_t { public byte[4] data; }
        public align(8) struct jmp_buf { public byte[312] data; }
    }
    #else {
        #error "cstd.defs: no arm for this target"
    }
}
#elif target_os == TargetOS.MacOS and target_arch == TargetArch.AArch64 {
    public type wchar_t = int;
    public type wint_t = int;
    public type clock_t = ulong;
    public type wctype_t = uint;
    public type wctrans_t = uint;
    public align(8) struct fpos_t { public byte[8] data; }
    public align(8) struct mbstate_t { public byte[128] data; }
    public align(8) struct fenv_t { public byte[16] data; }
    public align(2) struct fexcept_t { public byte[2] data; }
    public align(4) struct jmp_buf { public byte[192] data; }
    public align(8) struct tm {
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
    public align(8) struct lconv {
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
        private byte[8] _reserved;
    }
    public struct ldiv_t {
        public long quot;
        public long rem;
    }
}
#else {
    #error "cstd.defs: no arm for this target"
}

