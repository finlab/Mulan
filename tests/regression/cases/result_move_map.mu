unit result_move_map;

use std.result;

nocopy struct Payload { int value; }
nocopy struct Failure { int code; }

int main() {
    Result<Payload, Failure> ok = Ok(Payload(6));
    Result<int, Failure> mapped = (move ok).map(lambda (Payload p) => p.value);
    int value = (move mapped).unwrap();
    if value != 6 { return 1; }

    Result<Payload, Failure> err = Err(Failure(7));
    Result<int, Failure> kept = (move err).map(lambda (Payload p) => p.value);
    if kept.is_ok() { return 2; }
    int code = 0;
    match move kept {
        Ok(_): { return 3; }
        Err(error): { code = error.code; }
    }
    if code != 7 { return 4; }
    return 0;
}
