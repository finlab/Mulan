unit para_trailing_semi;

// S16.2.R01.5 / R02.4: the trailing `;` of a section/body value statement is optional and
// does not change the value semantics of expression-form `para` / `para for`.
int main() {
    int[3] a = [1, 2, 3];
    int[2] r = para {
        { 40 + 2; }
        { 7 * 6; }
    };
    if r[0] != 42 or r[1] != 42 { return 1; }
    int[] s = para for x in a {
        x * 10;
    };
    if s.length() != 3 or s[0] != 10 or s[1] != 20 or s[2] != 30 { return 2; }
    return 0;
}
