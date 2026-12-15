// for_move_const — moving out of a const sequence would leave readonly storage moved-from
// (S05.2.R04.4).
unit for_move_const;

int main() {
    const int[2] a = [1, 2];
    for move x in a {
        int y = x;
    }
    return 0;
}
