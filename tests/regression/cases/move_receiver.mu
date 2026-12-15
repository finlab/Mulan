unit move_receiver;

use std.option;

struct Copyable { int v; Copyable take() move { return move this; } }
nocopy struct Owned { int v; Owned take() move { return move this; } }

Option<Owned> make_owned() { return Some(Owned(5)); }

int main() {
    Copyable c = {1};
    Copyable d = c.take();
    if c.v != 1 { return 1; }
    if d.v != 1 { return 2; }

    Owned o = {3};
    Owned p = (move o).take();
    if p.v != 3 { return 3; }

    const Option<int> co = Some(4);
    if co.unwrap() != 4 { return 4; }

    Owned q = make_owned().unwrap();
    if q.v != 5 { return 5; }

    const Option<int> cm = Some(6);
    Option<int> cmapped = cm.map(lambda (int x) => x + 1);
    if cmapped.unwrap() != 7 { return 6; }
    if not cm.is_some() { return 7; }
    return 0;
}
