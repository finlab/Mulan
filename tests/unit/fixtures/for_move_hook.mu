struct Tracked {
    int* moves;
    int* dtors;

    Tracked(int* m, int* d) {
        moves = m;
        dtors = d;
    }
    ~Tracked() {
        // SAFETY: dtors points at a live caller local
        unsafe { *dtors = *dtors + 1; }
    }
    Tracked(const ref Tracked other) {
        moves = other.moves;
        dtors = other.dtors;
    }
    void operator=(const ref Tracked other) {
        moves = other.moves;
        dtors = other.dtors;
    }
    Tracked(move Tracked other) {
        moves = other.moves;
        dtors = other.dtors;
        // SAFETY: moves points at a live caller local
        unsafe { *moves = *moves + 1; }
    }
    void operator=(move Tracked other) {
        moves = other.moves;
        dtors = other.dtors;
    }
}

int main() {
    int moves = 0;
    int dtors = 0;
    Tracked[2] items = [Tracked(&moves, &dtors), Tracked(&moves, &dtors)];
    moves = 0;
    dtors = 0;
    for move x in items { }
    // Each iteration move-constructs a fresh `x` and destroys it at the end of the body.
    if moves != 2 { return 1; }
    if dtors != 2 { return 2; }
    return 0;
}
