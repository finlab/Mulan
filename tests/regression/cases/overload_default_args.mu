unit overload_default_args;

// Default arguments participate in overload filtering: a candidate whose trailing
// parameters have defaults stays viable for a shorter call (S06.3.R01).

int pick(int a, int b = 5) { return 100 + a + b; }
int pick(bool flag) { return 200; }

struct Box {
    int v;

    Box(int x) { v = x; }
    int take(int a, int b = 2) { return v + a + b; }
    int take(bool flag) { return 0; }
    static int make(int a, int b = 3) { return 300 + a + b; }
    static int make(bool flag) { return 400; }
}

int main() {
    if (pick(1) != 106) { return 1; }
    if (pick(true) != 200) { return 2; }
    Box box = Box(10);
    if (box.take(1) != 13) { return 3; }
    if (box.take(true) != 0) { return 4; }
    if (Box.make(1) != 304) { return 5; }
    if (Box.make(true) != 400) { return 6; }
    return 0;
}
