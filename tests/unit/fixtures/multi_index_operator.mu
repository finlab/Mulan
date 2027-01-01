interface IGrid {
    ref int operator[](isize i, isize j);
}

class CGrid : IGrid {
    int[2][2] d;

    ref int operator[](isize i, isize j) { return d[i][j]; }
}

struct Grid {
    int[2][2] d;

    ref int operator[](isize i, isize j) { return d[i][j]; }
}

struct Cube {
    int[2][2][2] d;

    ref int operator[](isize i, isize j, isize k) { return d[i][j][k]; }
}

int main() {
    Grid g = {};
    g[0, 1] = 5;
    if g[1, 0] != 0 { return 1; }
    if g[0, 1] != 5 { return 2; }

    Cube c = {};
    c[1, 0, 1] = 6;
    if c[1, 0, 1] != 6 { return 3; }

    CGrid h = new CGrid();
    IGrid ig = h;
    // SAFETY: ig refers to the live CGrid object
    unsafe {
        ig[0, 1] = 7;
        if ig[1, 0] != 0 { return 4; }
        if ig[0, 1] != 7 { return 5; }
    }
    return 0;
}