unit numeric_widening_narrow;

int main() {
    uint u = 4294967295u;
    long a = u + 1L;
    long b = 1L + u;
    long c = u * 2L;
    long d = u - 1L;
    long e = u / 2L;
    long f = u % 3L;
    ushort s = 65535;
    int g = s + 1;
    byte y = 255;
    int h = y + 1;
    if a != 4294967296L { return 1; }
    if b != 4294967296L { return 2; }
    if c != 8589934590L { return 3; }
    if d != 4294967294L { return 4; }
    if e != 2147483647L { return 5; }
    if f != 0L { return 6; }
    if g != 65536 { return 7; }
    if h != 256 { return 8; }
    return 0;
}
