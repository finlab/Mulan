// generic_union_xunit.mu — a generic union declared in another unit
unit generic_union_xunit;

use genx.slot;
use cstd.stdio;

#if sizeof(genx.slot.Slot<int>) == 4 {
    const int A = 1;
}
#else {
    const int A = 0;
}

#if sizeof(Slot<long>) == 8 {
    const int B = 1;
}
#else {
    const int B = 0;
}

int main() {
    // SAFETY: the test driver only reads its own values and writes stdout.
    unsafe {
        if A != 1 or B != 1 { puts(c"imported directive sizeof"); return 1; }

        Slot<int> a = { value = 7 };
        if a.value != 7 { puts(c"unqualified instance"); return 2; }

        genx.slot.Slot<long> b = { 9 };
        if b.value != 9 { puts(c"qualified instance"); return 3; }

        // A unit-qualified type name is a `sizeof` type operand in expressions too,
        // generic or not, not only inside `#if` directives.
        if sizeof(genx.slot.Plain) as int != 4 { puts(c"qualified sizeof"); return 4; }
        if sizeof(genx.slot.Slot<int>) as int != 4 { puts(c"qualified sizeof"); return 5; }
        if sizeof(genx.slot.Slot<long>) as int != 8 { puts(c"qualified sizeof long"); return 6; }

        puts(c"generic union xunit ok");
    }
    return 0;
}
