struct Buf<N: isize> {
    int[N] data;
    int used;
}

struct Pair<T, N: isize> {
    T[N] items;
}

int main() {
    Buf<3> b = {[1, 2, 3], 3};
    if b.data[0] != 1 { return 1; }
    if b.data[2] != 3 { return 2; }
    Buf<5> big = {[0, 0, 0, 0, 7], 1};
    if big.data[4] != 7 { return 3; }
    if sizeof(Buf<3>) as int != 16 { return 4; }
    if sizeof(Buf<5>) as int != 24 { return 5; }
    Pair<int, 2> p = {[4, 5]};
    if p.items[1] != 5 { return 6; }
    return 0;
}