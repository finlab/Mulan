unit string_index;

use cstd.stdio;

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        String s = "abc";
        if s[0] != (97 as byte) or s[1] != (98 as byte) or s[2] != (99 as byte) {
            return 1;
        }

        int caught = 0;
        try {
            byte past_end = s[3];
            return 2;
        } catch (IndexException e) {
            caught = caught + 1;
        }
        try {
            byte past_end = s[4];
            return 3;
        } catch (IndexException e) {
            caught = caught + 1;
        }
        if caught != 2 { return 4; }

        // SAFETY: index 1 is within the string, so the unchecked read cannot fail.
        if s.at(1) != (98 as byte) { return 5; }
        puts(c"string index ok");
    }
    return 0;
}
