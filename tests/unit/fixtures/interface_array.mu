interface Getter {
    int get();
}

class IntBox : Getter {
    int value;

    IntBox(int v) {
        this.value = v;
    }

    int get() {
        return this.value;
    }
}

int main() {
    IntBox a = new IntBox(3);
    IntBox b = new IntBox(4);
    Getter[2] gs = [a, b];
    return gs[0].get() + gs[1].get() - 7;
}
