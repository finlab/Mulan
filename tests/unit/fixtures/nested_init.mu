struct Grid {
    int[2] row;
    int[2][2] rows;
}

int main() {
    Grid g = {[1, 2], [[3, 4], [5, 6]]};
    return g.row[0] + g.row[1] + g.rows[0][0] + g.rows[1][1] - 12;
}
