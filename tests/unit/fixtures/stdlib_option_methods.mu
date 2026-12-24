use std.option;
use std.result;

int double_it(int x) {
    return x * 2;
}

int main() {
    Option<int> some = Some(5);
    Option<int> none = None;
    if not some.is_some() { return 1; }
    if none.is_some() { return 2; }
    if not none.is_none() { return 3; }
    if some.unwrap_or(0) != 5 { return 4; }
    if none.unwrap_or(7) != 7 { return 5; }
    if some.unwrap() != 5 { return 6; }

    Result<int, int> ok = Ok(3);
    Result<int, int> err = Err(4);
    if not ok.is_ok() { return 7; }
    if ok.is_err() { return 8; }
    if not err.is_err() { return 9; }
    if ok.unwrap() != 3 { return 10; }
    if err.unwrap_or(1) != 1 { return 11; }

    int caught = 0;
    try {
        int value = none.unwrap();
        caught = value;
    } catch (InvalidOperationException e) {
        caught = 7;
    }
    if caught != 7 { return 12; }

    if not some.is_some() { return 13; }
    if none.unwrap_or(9) != 9 { return 14; }

    Option<int> mapped_some = some.map(double_it);
    match mapped_some {
        Some(mapped_value): { if (mapped_value != 10) { return 15; } }
        None: { return 16; }
    }
    Option<int> mapped_none = none.map(double_it);
    match mapped_none {
        Some(_): { return 17; }
        None: { }
    }

    Result<int, int> ok_mapped = ok.map(double_it);
    match ok_mapped {
        Ok(mapped_ok): { if (mapped_ok != 6) { return 18; } }
        Err(_): { return 19; }
    }
    Result<int, int> err_mapped = err.map(double_it);
    match err_mapped {
        Ok(_): { return 20; }
        Err(mapped_err): { if (mapped_err != 4) { return 21; } }
    }
    return 0;
}
