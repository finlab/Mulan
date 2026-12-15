const int N = 4;
const int M = N * 2;
const bool FLAG = true;
const String GREETING = "hi";

enum Color { Red, Green }
const Color PICK = Color.Green;

struct Pair { int a; int b; }
const int PAIR_SIZE = sizeof(Pair);
const int B_OFFSET = offsetof(Pair, b);
const byte* NULL_PTR = null;

int main() {
    int[M] values = [];
    if values.length() != 8 { return 1; }
    if FLAG == false { return 2; }
    if GREETING.length() != 2 { return 3; }
    if PAIR_SIZE != 8 { return 4; }
    if B_OFFSET != 4 { return 5; }
    if NULL_PTR != null { return 6; }
    if PICK != Color.Green { return 7; }
    return N - 4;
}