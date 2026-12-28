unit const_ref_return_temporary;

const ref int identity(const ref int x) { return x; }

int main() {
    const ref int r = identity(1);
    return r - 1;
}
