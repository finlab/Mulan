unit lambda_return_type;

type F = (int) => int;

int main() {
    F f = lambda (int x) => "s";
    return f(1);
}
