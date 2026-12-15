struct Tracked {
    int* moves;

    Tracked(int* p) { moves = p; }
    ~Tracked() { }
    Tracked(const ref Tracked other) { moves = other.moves; }
    void operator=(const ref Tracked other) { moves = other.moves; }
    Tracked(move Tracked other) { moves = other.moves; }
    void operator=(move Tracked other) {
        moves = other.moves;
        // SAFETY: moves points at a live caller local
        unsafe { *moves = *moves + 1; }
    }
}

int main() {
    int moves = 0;
    Tracked[2] items = [Tracked(&moves), Tracked(&moves)];
    for move x in items { }
    return moves - 2;
}