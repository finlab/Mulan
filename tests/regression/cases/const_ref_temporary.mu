unit const_ref_temporary;

void f(const ref int x) { }

int main() {
    f(1);
    return 0;
}
