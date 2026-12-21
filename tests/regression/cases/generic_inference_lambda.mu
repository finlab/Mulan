unit generic_inference_lambda;

use cstd.stdio;
use std.option;
use std.result;

struct Box<T> {
    T v;
    Box(T x) { v = x; }
}

Option<U> wrap_opt<U>(U value) {
    return Some(value);
}

Box<U> map_box<T, U>(Box<T> b, (T) => U f) {
    return Box<U>(f(b.v));
}

int main() {
    Option<int> a = Some(1);
    Option<int> b = (move a).and_then(lambda (int x) => Some(x + 1));
    Option<int> c = Some(2);
    Option<int> block = (move c).and_then(lambda (int x) => {
        if x == 0 { return None; }
        return Some(x * 3);
    });
    Option<int> d = Some(5);
    Option<Option<int>> mapped = (move d).map(lambda (int x) => Some(x + 1));
    Option<int> e = Some(7);
    Option<int> nested = (move e).and_then(lambda (int x) => wrap_opt(x * 2));
    Result<int, int> r = Ok(3);
    Result<int, int> chained = (move r).and_then(lambda (int x) => {
        if x == 0 { return Err(9); }
        return Ok(x + 4);
    });
    Result<int, int> r2 = Err(2);
    Result<int, int> kept_err = (move r2).map(lambda (int x) => x + 1);
    Box<int> box = Box<int>(6);
    Box<long> boxed = map_box(box, lambda (int v) => v as long);
    int bv = (move b).unwrap();
    int block_v = (move block).unwrap();
    int inner = (move mapped).unwrap().unwrap();
    int nested_v = (move nested).unwrap();
    int chained_v = (move chained).unwrap();
    int err_v = (move kept_err).unwrap_err();
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        printf(c"%d %d %d %d %d %d %ld\n", bv, block_v, inner, nested_v, chained_v,
               err_v, boxed.v);
        if bv != 2 or block_v != 6 { return 1; }
        if inner != 6 or nested_v != 14 { return 2; }
        if chained_v != 7 or err_v != 2 { return 3; }
        if boxed.v != 6 { return 4; }
    }
    return 0;
}
