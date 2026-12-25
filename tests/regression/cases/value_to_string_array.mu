unit value_to_string_array;

use cstd.stdio;
use std.fmt;

enum Tone { Low, High }

struct Labeled : IFormattable {
    int value;
    public String to_string() const {
        return f"N{this.value}";
    }
}

int main() {
    int[3] a = [1, 2, 3];
    if a.to_string() != "[1, 2, 3]" { return 1; }
    if std.fmt.to_string(a) != "[1, 2, 3]" { return 2; }
    if f"{a}" != "[1, 2, 3]" { return 3; }

    String[2] names = ["a", "b"];
    if f"{names}" != "[a, b]" { return 4; }
    int[] d = [4, 5];
    if d.to_string() != "[4, 5]" { return 5; }
    int[2][2] nested = [[1, 2], [3, 4]];
    if f"{nested}" != "[[1, 2], [3, 4]]" { return 6; }
    int[] empty = new int[0];
    if f"{empty}" != "[]" { return 7; }
    Tone[2] tones = [Tone.Low, Tone.High];
    if f"{tones}" != "[Low, High]" { return 8; }
    Labeled[2] labels = [Labeled(1), Labeled(2)];
    if f"{labels}" != "[N1, N2]" { return 9; }

    // SAFETY: test-driver output through C stdio.
    unsafe { puts(c"value to_string array ok"); }
    return 0;
}
