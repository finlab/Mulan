unit elements_more;

int sum(Elements<int> xs) {
    int total = 0;
    for x in xs { total = total + x; }
    return total;
}

int main() {
    int[3] a = [1, 2, 3];
    const int[3] ca = [4, 5, 6];
    int[] d = [7, 8];
    Elements<int> ea = a;
    Elements<int> eca = ca;
    Elements<int> ed = d;
    Elements<int> copy = ea;
    Elements<int> range = [1..4];
    Elements<int> empty = [];
    if ea.length() != 3 or eca.length() != 3 or ed.length() != 2 { return 1; }
    if copy.length() != 3 or copy[2] != 3 { return 2; }
    if range.length() != 3 or range[2] != 3 { return 3; }
    if empty.length() != 0 { return 4; }
    if sum(a) != 6 or sum(ca) != 15 or sum([4, 5]) != 9 or sum([]) != 0 { return 5; }
    int total = 0;
    for const ref x in eca { total = total + x; }
    if total != 15 { return 6; }
    int indexed = 0;
    for i, x in range { indexed = indexed + (i as int) + x; }
    if indexed != 9 { return 7; }
    int caught = 0;
    try {
        int bad = ea[3];
    } catch (IndexException e) {
        caught = 1;
    }
    if caught != 1 { return 8; }
    return 0;
}
