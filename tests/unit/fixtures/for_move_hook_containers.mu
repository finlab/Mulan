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
    Box box = {[Tracked(&box_moves), Tracked(&box_moves)]};
    for move x in box { }
    if box_moves != 2 { return 1; }

    int cursor_moves = 0;
    Cur cur = {[Tracked(&cursor_moves), Tracked(&cursor_moves)], 0};
    for move x in cur { }
    return cursor_moves - 2;
}