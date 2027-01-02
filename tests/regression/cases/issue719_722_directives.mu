unit issue719_722_directives;
variant V { A int; B long; }
struct Box<T, N: isize> { public T[N] data; }
#if sizeof(V) > 0 { const int OKV = 1; }
#if alignof(V) == 8 { const int OKVA = 1; }
#if sizeof(Elements<int>) == 16 { const int OKE = 1; }
#if alignof(Elements<int>) == 8 { const int OKEA = 1; }
#if sizeof(Box<long, 3>) == 24 { const int OKB = 1; }
#if sizeof(delegate (int) => int) == 16 { const int OKD = 1; }
int main() {
    if OKV + OKVA + OKE + OKEA + OKB + OKD != 6 { return 1; }
    return 0;
}
