struct Box {
    int v;
}

variant Pair {
    Both int;
    One int;
}

extend Box {
    T identity<T>(T x) const {
        return x;
    }

    Option<T> wrap<T>(T x) const {
        return Some(x);
    }
}

extend Pair {
    T first<T>(T fallback) const {
        match this {
            Both(v): { return v as T; }
            One(_): { return fallback; }
        }
        return fallback;
    }
}

extend Option<T> {
    Option<U> local_map<U>((T) => U f) const {
        match this {
            Some(item): { return Some(f(item)); }
            None: { return None; }
        }
        return None;
    }
}

int double_it(int x) {
    return x * 2;
}

int main() {
    Box b = {3};
    if (b.identity(7) != 7) { return 1; }
    Option<int> wrapped = b.wrap(9);
    match wrapped {
        Some(v): { if (v != 9) { return 2; } }
        None: { return 3; }
    }

    Pair both = Pair.Both(5);
    if (both.first(0) != 5) { return 4; }
    Pair one = Pair.One(5);
    if (one.first(8) != 8) { return 5; }

    Option<int> some = Some(21);
    Option<int> mapped = some.local_map(double_it);
    match mapped {
        Some(v): { if (v != 42) { return 6; } }
        None: { return 7; }
    }
    Option<int> none = None;
    Option<int> none_mapped = none.local_map(double_it);
    match none_mapped {
        Some(_): { return 8; }
        None: { }
    }
    return 0;
}
