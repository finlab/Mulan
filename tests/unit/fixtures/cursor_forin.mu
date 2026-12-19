struct Cur {
    int i;

    Cur(int x) { i = x; }
    Option<int> next() {
        if i >= 3 { return None; }
        i = i + 1;
        return Some(i);
    }
}

int main() {
    Cur c = Cur(0);
    int sum = 0;
    for x in c { sum = sum + x; }
    if sum != 6 { return 1; }

    Cur d = Cur(0);
    int refsum = 0;
    for x in d { refsum = refsum + x; }
    if refsum != 6 { return 2; }
    return 0;
}
