unit issue277_dup_capture;

type D = delegate () => int;

int main() {
    int x = 1;
    D d = [x, x] () => x;
    return d();
}
