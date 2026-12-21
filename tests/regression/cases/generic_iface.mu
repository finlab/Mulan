unit generic_iface;

use cstd.stdio;

interface ISeq<T> {
    isize length();
    T at(isize i);
}

struct Vec : ISeq<int> {
    int[] data;

    isize length() { return data.length(); }

    int at(isize i) { return data[i]; }
}

int sum_all<T>(T seq) where T: ISeq<int> {
    int total = 0;
    for i in 0..seq.length() {
        total = total + seq.at(i);
    }
    return total;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Vec v = {new int[3]};
        v.data[0] = 1;
        v.data[1] = 2;
        v.data[2] = 39;

        int s = sum_all<Vec>(v);
        if s == 42 { puts(c"generic iface ok"); }
    }
    return 0;
}