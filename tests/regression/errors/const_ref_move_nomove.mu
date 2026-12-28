unit const_ref_move_nomove;

nomove struct N { int v; }

int read(const ref N x) { return x.v; }

int main() {
    N n = {1};
    return read(move n);
}
