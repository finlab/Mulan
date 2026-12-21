// iface_extend_cursor — interface extension methods are materialized lazily per concrete
// receiver type, so lazy cursor adapters can be structs with `Self`/`T`-dependent return
// types and chain through `.filter(...).map(...).to_array()` without recursive expansion.
unit iface_extend_cursor;

use cstd.stdio;

interface ISeq<T> {
    Option<T> next();

    T[] to_array() {
        T[] buffer = new T[0];
        isize length = 0;
        while true {
            Option<T> item = next();
            match move item {
                Some(value): {
                    if length == buffer.length() {
                        isize capacity = buffer.length() * 2;
                        if capacity < 4 { capacity = 4; }
                        T[] grown = new T[capacity];
                        // SAFETY: i < length <= buffer.length(); elements move into fresh storage.
                        unsafe {
                            for i in 0..length { grown[i] = move buffer[i]; }
                        }
                        buffer = move grown;
                    }
                    buffer[length] = move value;
                    length += 1;
                }
                None: { break; }
            }
        }
        T[] result = new T[length];
        // SAFETY: i < length <= buffer.length(); elements move into the exact result.
        unsafe {
            for i in 0..length { result[i] = move buffer[i]; }
        }
        return result;
    }
}

struct Range : ISeq<int> {
    private int cur;
    private int limit;

    public Range(int limit) {
        cur = 0;
        this.limit = limit;
    }

    public Option<int> next() {
        if cur >= limit { return None; }
        int value = cur;
        cur += 1;
        return Some(value);
    }
}

struct FilterSeq<T, C> : ISeq<T> {
    private C inner;
    private delegate (const ref T) => bool predicate;

    public FilterSeq(C inner, delegate (const ref T) => bool predicate) {
        this.inner = move inner;
        this.predicate = predicate;
    }

    public Option<T> next() {
        while true {
            Option<T> item = inner.next();
            match move item {
                Some(value): {
                    if this.predicate(value) { return Some(move value); }
                }
                None: { return None; }
            }
        }
        return None;
    }
}

struct MapSeq<T, U, C> : ISeq<U> {
    private C inner;
    private delegate (const ref T) => U f;

    public MapSeq(C inner, delegate (const ref T) => U f) {
        this.inner = move inner;
        this.f = f;
    }

    public Option<U> next() {
        Option<T> item = inner.next();
        match move item {
            Some(value): { return Some(this.f(value)); }
            None: { return None; }
        }
        return None;
    }
}

extend ISeq<T> {
    FilterSeq<T, Self> filter(delegate (const ref T) => bool p) move {
        return FilterSeq<T, Self>(move this, p);
    }

    MapSeq<T, U, Self> map<U>(delegate (const ref T) => U f) move {
        return MapSeq<T, U, Self>(move this, f);
    }
}

int sum_doubled<T>(T cursor) where T: ISeq<int> {
    int total = 0;
    while true {
        Option<int> item = cursor.next();
        match move item {
            Some(value): { total += value; }
            None: { break; }
        }
    }
    return total;
}

int main() {
    // Temporary move-receiver chain end-to-end.
    int[] result = Range(7)
        .filter(lambda (const ref int x) => x % 2 == 0)
        .map(lambda (const ref int x) => x * 10)
        .to_array();
    if result.length() != 4 { return 1; }
    if result[0] != 0 or result[1] != 20 or result[2] != 40 or result[3] != 60 {
        return 2;
    }

    // Nested adapters and constrained generic code.
    auto doubled = Range(4)
        .filter(lambda (const ref int x) => x > 0)
        .map(lambda (const ref int x) => x + 1);
    if sum_doubled(doubled) != 9 { return 3; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"iface extend cursor ok"); }
    return 0;
}
