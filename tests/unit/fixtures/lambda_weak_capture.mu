class Box {
    int v;

    Box(int x) { v = x; }
    int get(int unused) const { return v; }
}

delegate (int) => Option<Box> make_dead() {
    Box gone = new Box(9);
    return lambda [weak gone](int x) => gone.upgrade();
}

int main() {
    Box live = new Box(7);
    auto ok = lambda [weak live](int x) => live.upgrade();
    Option<Box> held = ok(0);
    if held.is_none() { return 1; }
    Box up = held.unwrap();
    if up.get(0) != 7 { return 2; }

    auto dead = make_dead();
    Option<Box> expired = dead(0);
    if expired.is_some() { return 3; }
    if dead(0).is_some() { return 4; }
    return 0;
}
