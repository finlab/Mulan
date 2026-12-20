unit sso_string;

use cstd.stdio;
use std.string;

int main() {
    // SSO layout is a library detail; pin its size so the inline representation stays tested.
    if sizeof(String) != 24 { return 1; }
    String tiny = "abc";
    String tiny_copy = tiny;
    String big = "0123456789012345678901234";
    String big_copy = big;
    String heap = big + "!";
    String heap_copy = heap;
    if tiny_copy != "abc" or big_copy != big or heap_copy != heap { return 2; }
    if tiny != "abc" or big.length() != 25 or heap.length() != 26 { return 3; }

    String sub_inline = tiny.substr(1, 1);
    if sub_inline != "b" { return 4; }
    String sub_static = big.substr(20, 5);
    if sub_static != "01234" { return 5; }
    String sub_heap = heap.substr(0, 5);
    if sub_heap != "01234" or sub_heap.length() != 5 { return 6; }

    String moved = move heap;
    if moved != heap_copy or moved.length() != 26 { return 7; }

    String[] arr = new String[3];
    arr[0] = "aa";
    arr[1] = big;
    arr[2] = tiny;
    if arr[0] != "aa" or arr[1] != big or arr[2] != "abc" { return 8; }

    String padded = "  hi  ";
    if padded.trim() != "hi" or padded.to_ascii_lower() != "  hi  " { return 9; }
    String[] parts = "a,b,c".split(",").to_array();
    if parts.length() != 3 or parts[1] != "b" { return 10; }

    StringBuilder builder = StringBuilder.with_capacity(2);
    builder.append("hi");
    builder.append("0123456789012345678901234");
    String built = builder.to_string();
    if built != "hi0123456789012345678901234" or built.length() != 27 { return 11; }

    String formatted = f"{42}";
    if formatted != "42" or formatted[1] != (50 as byte) { return 12; }

    // SAFETY: the test driver owns stdout.
    unsafe { puts(c"sso ok"); }
    return 0;
}
