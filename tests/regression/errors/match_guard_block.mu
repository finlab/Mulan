unit match_guard_block;

// A match guard is an expression: a block does not parse, and recovery must stay inside
// the arm instead of leaking the rest of the function into top-level declarations.
int main() {
    int r = match 5 {
        n if { n > 0 }: 10;
        else: 20;
    };
    return r;
}
