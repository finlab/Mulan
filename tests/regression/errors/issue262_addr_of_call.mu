unit issue262_addr_of_call;

int f() { return 1; }

int main() {
    int* p = &f();
    return 0;
}
