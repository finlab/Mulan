unit stringeq;

use cstd.stdio;

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        String a = "abc";
        String b = "abc";
        String c = "abd";
        String z = String();
        if a == b { puts(c"eq ok"); }
        if a != c { puts(c"ne ok"); }
        if z == "" { puts(c"zero eq empty ok"); }
        if z.length() == 0 { puts(c"len ok"); }
        if a == "abc" { puts(c"literal eq ok"); }
    }
    return 0;
}