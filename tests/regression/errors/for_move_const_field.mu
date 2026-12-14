// for_move_const_field — constness follows the member chain: a const struct's array field
// is const storage too (S05.2.R04.4).
unit for_move_const_field;

struct S { int[2] a; }

int main() {
    const S s = {{1, 2}};
    for move x in s.a {
        int y = x;
    }
    return 0;
}
