unit range_fill_full_i64;

const long MIN = -9223372036854775808;
const long MAX = 9223372036854775807;
const int[2] A = [MIN..=MAX];

int main() {
    return A[0];
}
