struct Holder {
    int x;

    int get() {
        return this.x;
    }
}

int make_int() {
    return 5;
}

T identity<T>(T value) {
    return value;
}

class Pick {
    int value;

    Pick(int x) {
        this.value = x;
    }

    Pick(bool b) {
        this.value = 10;
    }

    int get() {
        return this.value;
    }
}

int main() {
    Pick a = new Pick(7);
    Pick b = new Pick(true);
    Pick c = new Pick(1 + 2);
    Pick d = new Pick(not false);
    Holder h = {4};
    Pick e = new Pick(h.x);
    Pick f = new Pick(make_int());
    Pick g = new Pick(h.get());
    Pick i = new Pick(identity<int>(5));
    Pick j = new Pick(identity(6));
    return a.get() - 7 + b.get() - 10 + c.get() - 3 + d.get() - 10
         + e.get() - 4 + f.get() - 5 + g.get() - 4 + i.get() - 5 + j.get() - 6;
}
