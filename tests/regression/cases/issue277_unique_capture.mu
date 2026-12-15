unit issue277_unique_capture;

type D = delegate () => int;

int main() {
    int x = 2;
    int y = 3;
    D d = lambda [x, ref y] () => x + y;
    if d() != 5 { return 1; }
    y = 4;
    if d() != 6 { return 2; }
    return 0;
}
