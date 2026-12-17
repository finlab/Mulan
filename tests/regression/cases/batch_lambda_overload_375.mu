unit batch_lambda_overload_375;
int f(int x) { return 1; }
int f<T>((T) => int g) { return 2; }
int main() {
    int a = f(3);
    int b = f(lambda (int x) => x);
    return a - 1 + b - 2;
}
