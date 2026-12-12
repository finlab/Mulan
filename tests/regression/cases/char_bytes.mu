unit char_bytes;

use cstd.stdio;

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        // char: signed 8-bit (C style)
        char a = 'a';
        if (a as int) != 97 { puts(c"ascii char fail"); return 1; }
        char neg = 200 as char;          // 0xC8 as a signed byte = -56
        if (neg as int) != -56 { puts(c"signed char fail"); return 1; }
        char ff = '\xFF';                // bit pattern 0xFF = -1
        if (ff as int) != -1 { puts(c"char hex literal fail"); return 1; }
        char maxc = 127;
        if (maxc as int) != 127 { puts(c"char max fail"); return 1; }

        // byte: unsigned 8-bit (the only unsigned 8-bit type)
        byte hi = 200;
        if (hi as int) != 200 { puts(c"byte unsigned fail"); return 1; }
        byte maxb = 255;
        if (maxb as int) != 255 { puts(c"byte max fail"); return 1; }
        byte from_lit = 'a' as byte;     // char is signed 8-bit; cast to the unsigned byte
        if (from_lit as int) != 97 { puts(c"byte literal adapt fail"); return 1; }

        // char literals are signed 8-bit: '\xE4' has the bit pattern 0xE4 and the value -28
        if ('\xE4' as int) != -28 { puts(c"char literal value fail"); return 1; }
        char ca = 'a';
        if ca != 'a' { puts(c"char compare adapt fail"); return 1; }

        // String is a UTF-8 byte view: at(i) returns the raw byte
        String s = "中";                 // UTF-8: E4 B8 AD
        if s.length() != 3 { puts(c"string bytes fail"); return 1; }
        if (s.at(0) as int) != 0xE4 { puts(c"first byte fail"); return 1; }
        if (s.at(1) as int) != 0xB8 { puts(c"second byte fail"); return 1; }
        if (s.at(2) as int) != 0xAD { puts(c"third byte fail"); return 1; }
        int n = 0;
        for i in 0..s.length() {
            n += 1;
        }
        if n != 3 { puts(c"byte iteration fail"); return 1; }

        puts(c"char bytes ok");
    }
    return 0;
}
