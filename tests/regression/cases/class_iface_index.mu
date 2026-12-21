unit class_iface_index;

use cstd.stdio;

interface ISeq {
    isize length();
    int operator[](Self c, isize i);
}

class Store : ISeq {
    int[4] d;
    Store() {
        d[0] = 10;
        d[1] = 11;
        d[2] = 12;
        d[3] = 13;
    }
    isize length() { return 4; }
    int operator[](isize i) { return d[i]; }
}

int total<T>(T s) where T: ISeq {
    int sum = 0;
    for i in 0..(s.length() as int) {
        sum += s[i];
    }
    return sum;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Store st = new Store();
        int sum = total<Store>(st);
        if sum != 46 {
            printf(c"bad total %d\n", sum);
            return 1;
        }
        printf(c"class index ok\n");
    }
    return 0;
}