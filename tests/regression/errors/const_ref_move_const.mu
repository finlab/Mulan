unit const_ref_move_const;

int read(const ref int x) { return x; }

int main() {
    const int c = 1;
    return read(move c);
}
