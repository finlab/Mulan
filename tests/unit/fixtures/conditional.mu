int pick(bool c) {
    int a = if c { 1 } else { 0 };
    return a;
}

int main() {
    int zero = if 3 > 4 { 2 } else { 0 };
    return pick(true) - 1 + pick(false) + zero;
}
