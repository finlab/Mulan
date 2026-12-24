unit const_class_for_ref_mutate;

const class E : Exception {
private:
    int[2] xs;

public:
    E() {
        xs[0] = 0;
        xs[1] = 0;
    }

    void absorb(ref E other) const {
        for ref x in other.xs {
            x = 1;
        }
    }
}

int main() { return 0; }
