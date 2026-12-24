nocopy nomove struct Guard {
    int* flag;

    ~Guard() {
        // SAFETY: flag points at a live caller local
        unsafe {
            *flag = *flag + 1;
        }
    }
}

int boom() {
    int[2] a = [1, 2];
    return a[5];
}

int main() {
    int flag = 0;
    try {
        {
            Guard g = {&flag};
            int x = boom();
        }
    } catch (IndexException e) {
    }
    return flag - 1;
}
