variant V { A int; B; }

class Box {
    V slot;

    Box() { slot = V.A(5); }
}

int main() {
    Box b = new Box();
    int caught = 0;
    try {
        match b.slot {
            A(ref x): {
                b.slot = V.B;
                x = x + 1;
            }
            B: { }
        }
    } catch (BorrowConflictException e) {
        caught = 1;
    }
    if caught != 1 { return 1; }

    // A ref use without a tag change stays valid.
    Box c = new Box();
    int sum = 0;
    match c.slot {
        A(ref y): {
            y = y + 1;
            sum = y;
        }
        B: { }
    }
    if sum != 6 { return 2; }
    return 0;
}