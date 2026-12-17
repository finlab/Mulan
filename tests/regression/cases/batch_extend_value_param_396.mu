unit batch_extend_value_param_396;
struct Box<T, N: isize> { T[N] data; }
public extend Box<T, N: isize> {
    isize len() const { return N; }
}
int main() { Box<int, 3> b = {}; return b.len() as int - 3; }
