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

struct Box {
    Tracked[2] data;

    int length() const { return 2; }
    ref Tracked operator[](isize i) { return data[i]; }
}

struct Cur {
    Tracked[2] data;
    int i;

    bool next() {
        if i >= 2 { return false; }
        i = i + 1;
        return true;
    }
    ref Tracked current() { return data[i - 1]; }
}

int main() {
    int box_moves = 0;
    int box_dtors = 0;
    Box box = {[Tracked(&box_moves, &box_dtors), Tracked(&box_moves, &box_dtors)]};
    box_moves = 0;
    box_dtors = 0;
    for move x in box { }
    if box_moves != 2 or box_dtors != 2 { return 1; }

    int cursor_moves = 0;
    int cursor_dtors = 0;
    Cur cur = {[Tracked(&cursor_moves, &cursor_dtors),
                Tracked(&cursor_moves, &cursor_dtors)], 0};
    cursor_moves = 0;
    cursor_dtors = 0;
    for move x in cur { }
    if cursor_moves != 2 or cursor_dtors != 2 { return 2; }
    return 0;
}
