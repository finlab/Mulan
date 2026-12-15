class Box {
    int v;

    Box(int x) { v = x; }
    int get(int unused) const { return v; }
}

delegate (int) => int make_dead() {
    Box gone = new Box(9);
    return lambda [weak gone](int x) => gone.get(x);
}

int main() {
    Box live = new Box(7);
    auto ok = lambda [weak live](int x) => live.get(x);
    if ok(0) != 7 { return 1; }

    auto dead = make_dead();
    try {
        return dead(0) + 10;
    } catch (WeakExpiredError e) {
        return 0;
    }
}