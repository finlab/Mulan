// for_move_nomove — `for move` requires a movable element (S05.2.R04.1, 00 decision 87).
unit for_move_nomove;

nomove struct Res {
    int v;
}

int main() {
    Res[2] a = [Res(1), Res(2)];
    int sum = 0;
    for move x in a { sum = sum + x.v; }
    return sum;
}
