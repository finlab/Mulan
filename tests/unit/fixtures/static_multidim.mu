int main() {
    int[2][3] m = [];
    m[0][1] = 5;
    if m[1][2] != 0 { return 1; }
    if m[0][1] != 5 { return 2; }

    int[2][3] n = [[1, 2, 3], [4, 5, 6]];
    if n[1][2] != 6 { return 3; }

    int[2][2][2] cube = [];
    cube[1][1][1] = 7;
    if cube[1][1][1] != 7 { return 4; }
    return 0;
}
