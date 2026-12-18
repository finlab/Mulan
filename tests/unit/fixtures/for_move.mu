class C {
    int v;

    C(int x) { v = x; }
    int get() const { return v; }
}

struct Box {
    C[2] data;

    int length() const { return 2; }
    ref C operator[](isize i) { return data[i]; }
}

struct Cur {
    C[2] data;
    int i;

    bool next() {
        if i >= 2 { return false; }
        i = i + 1;
        return true;
    }
    ref C current() { return data[i - 1]; }
}

struct IntBox {
    int[2] data;

    int length() const { return 2; }
    ref int operator[](isize i) { return data[i]; }
}

struct IntCur {
    int[2] data;
    int i;

    bool next() {
        if i >= 2 { return false; }
        i = i + 1;
        return true;
    }
    ref int current() { return data[i - 1]; }
}

int main() {
    C[2] a = [new C(1), new C(2)];
    int sum = 0;
    for move x in a { sum = sum + x.get(); }
    if sum != 3 { return 1; }
    if a[0] != null or a[1] != null { return 8; }

    Box b = {[new C(1), new C(2)]};
    int boxsum = 0;
    for move x in b { boxsum = boxsum + x.get(); }
    if boxsum != 3 { return 3; }
    if b.data[0] != null or b.data[1] != null { return 9; }

    Cur cur = {};
    cur.data[0] = new C(1);
    cur.data[1] = new C(2);
    int cursum = 0;
    for move x in cur { cursum = cursum + x.get(); }
    if cursum != 3 { return 4; }
    if cur.data[0] != null or cur.data[1] != null { return 10; }

    int[2] values = [4, 5];
    int total = 0;
    for move x in values { total = total + x; }
    if total != 9 { return 2; }
    if values[0] != 0 or values[1] != 0 { return 5; }

    IntBox ib = {[6, 7]};
    int box_total = 0;
    for move x in ib { box_total = box_total + x; }
    if box_total != 13 or ib.data[0] != 0 or ib.data[1] != 0 { return 6; }

    IntCur ic = {};
    ic.data[0] = 8;
    ic.data[1] = 9;
    int cur_total = 0;
    for move x in ic { cur_total = cur_total + x; }
    if cur_total != 17 or ic.data[0] != 0 or ic.data[1] != 0 { return 7; }
    return 0;
}
