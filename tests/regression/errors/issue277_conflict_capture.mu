unit issue277_conflict_capture;

type D = delegate () => int;

int main() {
    int x = 1;
    D d = lambda [x, ref x] () => x;
    return d();
}
