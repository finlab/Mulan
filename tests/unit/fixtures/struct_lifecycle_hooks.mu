struct Tracked {
    int* copies;
    int* assigns;
    int* moves;
    int* move_assigns;

    ~Tracked() {}

    Tracked(int* c, int* a, int* m, int* ma) {
        copies = c;
        assigns = a;
        moves = m;
        move_assigns = ma;
    }

    Tracked(const ref Tracked other) {
        copies = other.copies;
        assigns = other.assigns;
        moves = other.moves;
        move_assigns = other.move_assigns;
        // SAFETY: counters point at live caller locals
        unsafe { *copies = *copies + 1; }
    }

    void operator=(const ref Tracked other) {
        copies = other.copies;
        assigns = other.assigns;
        moves = other.moves;
        move_assigns = other.move_assigns;
        // SAFETY: counters point at live caller locals
        unsafe { *assigns = *assigns + 1; }
    }

    Tracked(move Tracked other) {
        copies = other.copies;
        assigns = other.assigns;
        moves = other.moves;
        move_assigns = other.move_assigns;
        // SAFETY: counters point at live caller locals
        unsafe { *moves = *moves + 1; }
    }

    void operator=(move Tracked other) {
        copies = other.copies;
        assigns = other.assigns;
        moves = other.moves;
        move_assigns = other.move_assigns;
        // SAFETY: counters point at live caller locals
        unsafe { *move_assigns = *move_assigns + 1; }
    }
}

Tracked duplicate(Tracked value) {
    return value;
}

int consume(Tracked value) {
    return 0;
}

int main() {
    int copies = 0;
    int assigns = 0;
    int moves = 0;
    int move_assigns = 0;
    Tracked source = Tracked(&copies, &assigns, &moves, &move_assigns);
    Tracked copy = source;
    copy = source;
    Tracked moved = move copy;
    Tracked returned = duplicate(source);
    consume(source);
    moved = move source;
    return (copies - 4) + (assigns - 1) + (moves - 1) + (move_assigns - 1);
}
