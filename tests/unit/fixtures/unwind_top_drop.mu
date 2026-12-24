nocopy nomove struct Guard {
    int* flag;

    ~Guard() {
        // SAFETY: flag points at a live caller local
        unsafe {
            *flag = *flag + 1;
        }
    }
}

const class E : Exception {
    E(int x) {}
}

int fail(int* flag) {
    Guard g = {flag};
    throw new E(0);
}

int main() {
    int flag = 0;
    try {
        int x = fail(&flag);
    } catch (E e) {
    }
    return flag - 1;
}
