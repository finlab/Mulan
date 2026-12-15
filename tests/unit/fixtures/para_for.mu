int touch(int x) {
    return x + 1;
}

int main() {
    int[3] a = [1, 2, 3];
    para for x in a {
        int ignored = touch(x);
    }
    return 0;
}
