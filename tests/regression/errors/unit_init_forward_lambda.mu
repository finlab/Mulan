unit unit_init_forward_lambda;

const String A = (lambda () => B)();
const String B = "later";

int main() {
    return 0;
}
