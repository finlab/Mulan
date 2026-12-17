unit extend_static_bodyless;

interface Factory {
    static int make();
}

struct Plain {
    byte _;
}

extend Plain with Factory;

int main() {
    return Plain.make();
}
