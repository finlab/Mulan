// <stdint.h> typedefs for glibc.  int_fast16/32/64 are 64-bit `long` on
    // x86_64 glibc; int_fast8 is signed char.
    public type int8_t = char;
    public type uint8_t = byte;
    public type int16_t = short;
    public type uint16_t = ushort;
    public type int32_t = int;
    public type uint32_t = uint;
    public type int64_t = long;
    public type uint64_t = ulong;

    public type int_least8_t = char;
    public type uint_least8_t = byte;
    public type int_least16_t = short;
    public type uint_least16_t = ushort;
    public type int_least32_t = int;
    public type uint_least32_t = uint;
    public type int_least64_t = long;
    public type uint_least64_t = ulong;

    public type int_fast8_t = char;
    public type uint_fast8_t = byte;
    public type int_fast16_t = long;
    public type uint_fast16_t = ulong;
    public type int_fast32_t = long;
    public type uint_fast32_t = ulong;
    public type int_fast64_t = long;
    public type uint_fast64_t = ulong;

    public type intptr_t = isize;
    public type uintptr_t = usize;
    public type intmax_t = long;
    public type uintmax_t = ulong;