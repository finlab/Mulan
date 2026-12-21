unit issue452_qualified_enum;

use cstd.stdio;
use std.unicode;

int main() {
    GeneralCategory a = GeneralCategory.UppercaseLetter;
    GeneralCategory b = unicode.GeneralCategory.LowercaseLetter;
    GeneralCategory c = std.unicode.GeneralCategory.OtherLetter;
    // SAFETY: the test prints through C stdio.
    unsafe { printf(c"%d %d %d\n", a as int, b as int, c as int); }
    const GeneralCategory expected = std.unicode.GeneralCategory.UppercaseLetter;
    match b {
        std.unicode.GeneralCategory.LowercaseLetter: { return 0; }
        else: { return 1; }
    }
    return 2;
}
