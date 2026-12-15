type Byte = byte;
type Num = int;
type Pair = int[2];
type Triple<T> = T[3];
type Buffer<N: isize> = int[N];

struct Point {
    int x, y;
}

type P = Point;
type PNum = P;

struct Holder {
    Num value;
    Byte tag;
}

int main() {
    Byte b = 3;
    if (sizeof(Byte) != 1) { return 1; }
    Num n = 4;
    Pair p = [1, 2];
    Triple<int> t = [1, 2, 3];
    Buffer<4> buf = [0, 0, 0, 0];
    buf[3] = 9;
    P point = {10, 20};
    PNum other = {1, 1};
    Holder h = {7, 2};
    if (sizeof(Num) != 4) { return 2; }
    if (n != 4) { return 3; }
    if (p[0] + p[1] != 3) { return 4; }
    if (t[2] != 3) { return 5; }
    if (buf[3] != 9) { return 6; }
    if (point.x + point.y != 30) { return 7; }
    if (other.x + other.y != 2) { return 8; }
    if (sizeof(Pair) != sizeof(int) * 2) { return 9; }
    if (h.value != 7) { return 10; }
    if (h.tag != 2) { return 11; }
    return (b as int) - 3;
}
