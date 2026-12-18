int main() {
    int x = 1;
    return match x {
        y if
#if true { true }
#else { false }
: 1;
        else: 2;
    };
}
