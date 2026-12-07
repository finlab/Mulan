unit if_sizeof_generic_bad;

// Unsupported generic uses in directive sizeof: bare template, arity mismatch, unknown
// argument, and a by-value recursive instantiation.
struct Box<T> { T v; }
struct Bad<T> { Bad<T> v; }

#if sizeof(Box) == 0 {
    int bare;
}

#if sizeof(Box<int, long>) == 0 {
    int arity;
}

#if sizeof(Box<Missing>) == 0 {
    int unknown;
}

#if sizeof(Bad<int>) == 0 {
    int recursive;
}

int main() { return 0; }