int main() {
    int x = 1
#if true { + 2 }
#else { + 3 }
    ;
    return x - 3;
}
