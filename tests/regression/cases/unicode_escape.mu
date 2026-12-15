// unicode_escape.mu — `\u{...}` escapes: strings encoded as UTF-8, char literals limited to one byte
unit unicode_escape;

use cstd.stdio;
use cstd.string;

void print_int(int v) {
    // SAFETY: writes to stdout only; no pointer or memory access.
    unsafe {
        if v == 0 {
            putchar('0');
            return;
        }
        if v < 0 {
            putchar('-');
            v = -v;
        }
        int[20] digits = [];
        int i = 0;
        while v > 0 {
            digits[i] = v % 10;
            v /= 10;
            i += 1;
        }
        while i > 0 {
            i -= 1;
            putchar('0' + digits[i]);
        }
    }
}

void show(String s) {
    // SAFETY: writes the UTF-8 bytes of a live String to stdout.
    unsafe {
        for i in 0..s.length() {
            putchar(s.at(i) as int);
        }
        putchar('\n');
    }
}

void show_bytes(String s) {
    // SAFETY: writes the UTF-8 bytes of a live String to stdout.
    unsafe {
        for i in 0..s.length() {
            if i > 0 {
                putchar(' ');
            }
            print_int(s.at(i) as int);
        }
        putchar('\n');
    }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        // ---------- ASCII code points ----------
        show("\u{41}\u{42}\u{43}");          // ABC
        print_int(strlen(c"\u{41}") as int); putchar('\n');   // 1

        // ---------- 2 / 3 / 4 byte code points encoded as UTF-8 ----------
        show("\u{E9}");                      // é
        show("\u{4E2D}\u{6587}");            // Chinese text
        show("\u{1F600}");                   // 😀
        print_int(strlen(c"\u{E9}") as int); putchar('\n');     // 2
        print_int(strlen(c"\u{4E2D}") as int); putchar('\n');   // 3
        print_int(strlen(c"\u{1F600}") as int); putchar('\n');  // 4

        // ---------- UTF-8 bytes ----------
        show_bytes("\u{4E2D}");              // 228 184 173
        show_bytes("\u{1F600}");             // 240 159 152 128

        // ---------- same as raw UTF-8 in the source ----------
        if "\u{4E2D}" == "中" {
            puts(c"same as raw utf-8");
        }

        // ---------- char literals: single-byte code points ----------
        print_int('\u{41}'); putchar('\n');  // 65
        print_int('\u{E9}'); putchar('\n');  // -23 (char is signed 8-bit)
        char c = '\u{FF}';                   // bit pattern 0xFF → char is i8
        print_int(c); putchar('\n');         // -1

        // ---------- upper/lowercase hex, leading zeros ----------
        show("\u{0061}\u{6a}\u{0041}");      // ajA
    }

    return 0;
}
