use std.option;
use std.result;

int main() {
    Option<int> some = Some(5);
    Option<int> none = None;
    if not some.is_some() { return 1; }
    if some.is_none() { return 2; }
    if not none.is_none() { return 3; }
    if some.unwrap_or(0) != 5 { return 4; }
    if none.unwrap_or(7) != 7 { return 5; }

    Result<int, int> ok = Ok(3);
    Result<int, int> err = Err(9);
    if not ok.is_ok() { return 6; }
    if err.is_ok() { return 7; }
    if not err.is_err() { return 8; }
    if ok.unwrap_or(0) != 3 { return 9; }
    if err.unwrap_or(1) != 1 { return 10; }

    // A managed payload keeps its reference count through the helpers.
    int flag = 0;
    Option<int*> pointer = Some(&flag);
    if pointer.unwrap_or(null) != &flag { return 11; }
    return 0;
}