int sum3<N: isize>(int[N] values) {
    return sizeof(int[N]) as int;
}

struct Box {
    int[4] data;

    int width<N: isize>() const {
        return sizeof(int[N]) as int;
    }
}

int main() {
    int[3] a = [1, 2, 3];
    if (sum3(a) != 12) { return 1; }
    if (sum3<3>(a) != 12) { return 2; }
    Box b = {[1, 2, 3, 4]};
    if (b.width<4>() != 16) { return 3; }
    return 0;
}
