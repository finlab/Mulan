unit for_value_move_only;

// S05.2.R04.4: a value binding copies the element; a move-only element requires
// `for ref` or `for move`.
nocopy struct Res {
    int v;
}

int main() {
    Res[2] a = {};
    for x in a {
        int ignored = x.v;
    }
    return 0;
}
