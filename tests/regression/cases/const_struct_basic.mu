unit const_struct_basic;

use cstd.stdio;

const struct Date {
    const int year;
    const int month;
    const int day;

    Date(int y, int m, int d) : year(y), month(m), day(d) { }

    int stamp() const { return year * 10000 + month * 100 + day; }
}

int main() {
    Date d = Date(2026, 12, 14);
    // SAFETY: stdout only.
    unsafe { printf(c"%d\n", d.stamp()); }
    if d.stamp() == 20261214 { return 0; }
    return 1;
}
