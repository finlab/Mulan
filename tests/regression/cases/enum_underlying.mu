unit enum_underlying;

// `enum E : T` selects the underlying integer scalar: layout, signedness, casts,
// f-string formatting, runtime variant checks, and C variadic promotion follow T.
use cstd.stdio;
use std.string;

enum ByteE : byte { A = 0, B = 200, C = 255 }
enum CharE : char { Neg = -1, Pos = 127 }
enum ShortE : short { Min = -32768, Max = 32767 }
enum UShortE : ushort { Max = 65535 }
enum IntE : int { Neg = -1, Val = 5 }
enum UIntE : uint { Max = 4294967295u }
enum LongE : long { Big = 5000000000, Neg = -1 }
enum DefaultE { A, B = 3 }

type Flags = byte;
enum AliasE : Flags { Top = 255 }

const ByteE CB = 200 as ByteE;

#if sizeof(ByteE) == 1 and alignof(LongE) == 8 { const int GATE = 1; }
#else { const int GATE = 0; }

int main() {
    // SAFETY: single-threaded test driver writing to stdout through C stdio.
    unsafe {
        if not (sizeof(ByteE) == 1 and sizeof(CharE) == 1 and sizeof(ShortE) == 2 and
                sizeof(UShortE) == 2 and sizeof(IntE) == 4 and sizeof(UIntE) == 4 and
                sizeof(LongE) == 8 and sizeof(DefaultE) == 4 and
                alignof(ByteE) == 1 and alignof(ShortE) == 2 and alignof(LongE) == 8) {
            return 1;
        }
        printf(c"sizes %d %d %d %d %d %d %d %d gate %d\n",
            sizeof(ByteE) as int, sizeof(CharE) as int, sizeof(ShortE) as int,
            sizeof(UShortE) as int, sizeof(IntE) as int, sizeof(UIntE) as int,
            sizeof(LongE) as int, sizeof(DefaultE) as int, GATE);

        // Widening casts sign-extend or zero-extend by the underlying signedness.
        if (ByteE.B as long) != 200 { return 2; }
        if (CharE.Neg as long) != -1 { return 3; }
        if (ShortE.Min as long) != -32768 { return 4; }
        if (UShortE.Max as long) != 65535 { return 5; }
        if (UIntE.Max as long) != 4294967295 { return 6; }
        if (LongE.Big as long) != 5000000000 { return 7; }
        if (LongE.Big as int) != 705032704 { return 8; }
        printf(c"casts %lld %lld %lld %lld %lld %lld\n",
            ByteE.B as long, CharE.Neg as long, ShortE.Min as long,
            UShortE.Max as long, UIntE.Max as long, LongE.Big as long);

        // Comparisons use the underlying signedness.
        if not (CharE.Neg < CharE.Pos) { return 9; }
        if not (IntE.Neg < IntE.Val) { return 10; }
        if not (LongE.Neg < LongE.Big) { return 11; }
        if not (ByteE.A < ByteE.B) { return 12; }
        int c1 = 0;
        if CharE.Neg < CharE.Pos { c1 = 1; }
        int c2 = 0;
        if IntE.Neg < IntE.Val { c2 = 1; }
        int c3 = 0;
        if LongE.Neg < LongE.Big { c3 = 1; }
        int c4 = 0;
        if ByteE.A < ByteE.B { c4 = 1; }
        printf(c"cmp %d %d %d %d\n", c1, c2, c3, c4);

        // Defaults, constants, alias, and match by variant.
        if ByteE() != ByteE.A { return 13; }
        if CB != ByteE.B { return 14; }
        if AliasE.Top as int != 255 { return 15; }
        int seen = 0;
        match ByteE.B {
            ByteE.A: { seen = 1; }
            ByteE.B: { seen = 2; }
            ByteE.C: { seen = 3; }
        }
        if seen != 2 { return 16; }

        // Runtime integer-to-enum value check still names a variant value.
        ByteE ok = 200 as ByteE;
        if ok != ByteE.B { return 17; }
        int caught = 0;
        try {
            ByteE bad = 201 as ByteE;
            if bad == ByteE.A { caught = 9; }
        } catch (TypeCastException e) {
            caught = 1;
        }
        if caught != 1 { return 18; }

        String fmt = f"{ByteE.B}|{CharE.Neg}|{UShortE.Max}|{UIntE.Max}|{LongE.Big}|{LongE.Neg}|{ShortE.Min}|{(IntE.Neg as int):x}";
        printf(c"fmt %s\n", fmt.cstr());

        // C variadic promotion widens sub-int enums to int by underlying signedness.
        printf(c"varargs %d %d %lld\n", ByteE.B, CharE.Neg, LongE.Big);

        LongE[2] arr = [LongE.Big, LongE.Neg];
        if (arr[1] as long) != -1 { return 19; }
        printf(c"done\n");
    }
    return 0;
}
