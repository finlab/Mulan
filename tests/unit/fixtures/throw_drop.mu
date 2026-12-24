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

int main() {
    int flag = 0;
    try {
        {
            Guard g = {&flag};
            throw new E(0);
        }
    } catch (E e) {
    }
    return flag - 1;
}
