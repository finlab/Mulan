unsafe int counter;
unsafe int* ptr;

int main() {
    // SAFETY: single-threaded test global
    unsafe {
        counter = 5;
        if counter != 5 { return 1; }
        counter += 1;
        counter++;
        if counter != 7 { return 2; }
        counter -= 2;
        if counter != 5 { return 3; }

        int[2] a = [1, 2];
        ptr = &a[0];
        ptr++;
        if ptr != &a[1] { return 4; }

        int* addr = &counter;
        *addr = 9;
        if counter != 9 { return 5; }
        return 0;
    }
}