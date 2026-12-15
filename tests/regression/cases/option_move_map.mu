unit option_move_map;

use std.option;

nocopy struct Payload { int value; }

int main() {
    Option<Payload> some = Some(Payload(5));
    Option<int> mapped = (move some).map(lambda (Payload p) => p.value);
    int value = (move mapped).unwrap();
    if value != 5 { return 1; }

    Option<Payload> none = None;
    Option<int> empty = (move none).map(lambda (Payload p) => p.value);
    if empty.is_some() { return 2; }
    return 0;
}
