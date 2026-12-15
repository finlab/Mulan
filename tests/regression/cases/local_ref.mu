unit local_ref;

use cstd.stdio;

struct Box {
    int v;

    ref int get_ref() { return v; }
}

class Cell {
public:
    int v;

    Cell(int x) { v = x; }
    ref int get_ref() { return v; }
}

ref int free_ref(ref int x) { return x; }

void bump(ref int x) { x += 1; }

int main() {
    int a = 1;
    {
        ref int r = a;
        r = 5;
        bump(r);
    }
    if a != 6 { return 1; }

    {
        const ref int c1 = a;
        const ref int c2 = a;
        int sum = c1 + c2 + a;
        if sum != 18 { return 2; }
    }

    {
        ref int r = free_ref(a);
        r += 2;
    }
    if a != 8 { return 3; }

    Box box = {10};
    {
        ref int r = box.v;
        r = 20;
    }
    {
        ref int r = box.get_ref();
        r += 1;
    }
    if box.v != 21 { return 4; }

    Cell c = new Cell(1);
    {
        ref int r = c.v;
        r = 4;
    }
    {
        ref int r = c.get_ref();
        r = 9;
    }
    if c.v != 9 { return 5; }

    int[3] arr = [1, 2, 3];
    {
        ref int e = arr[1];
        e = 7;
    }
    if arr[1] != 7 { return 6; }

    int[] dyn = [4, 5, 6];
    {
        ref int e = dyn[2];
        e = 8;
    }
    if dyn[2] != 8 { return 7; }

    // SAFETY: prints a static C string literal to stdout in the test driver.
    unsafe {
        puts(c"local ref ok");
    }
    return 0;
}
