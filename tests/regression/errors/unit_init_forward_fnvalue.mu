unit unit_init_forward_fnvalue;

type F = () => String;
String read_b() { return B; }
const F L = read_b;
const String A = L();
const String B = "later";

int main() {
    return 0;
}
