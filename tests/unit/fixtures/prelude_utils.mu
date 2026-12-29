unit prelude_utils;

int main() {
    Option<int> value = Some(1);
    if value.is_none() { return 1; }
    Result<int, int> failed = Err(2);
    try {
        failed.expect("boom");
        return 2;
    } catch (ExpectationException e) {
        if e.message != "boom" { return 3; }
    }
    Box<int> box = Box<int>(4);
    if box.value() != 4 { return 4; }
    return 0;
}
