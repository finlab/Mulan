unit para_for_const_ref;

// 00 decision 34 / 16 S16.2.R02.1: `para for const ref` is not provided in 0.1 either.
int main() {
    int[2] a = [1, 2];
    para for const ref x in a {
        int y = x;
    }
    return 0;
}
