unit dynamic_spelling_removed;

interface I { int get() const; }

class C : I {
    int get() const { return 1; }
}

int main() {
    dynamic I d = new C();
    return d.get();
}
