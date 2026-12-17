unit batch_lambda_immediate_387;
int main() {
    int x = 1;
    return (lambda [x] () => x + 1)() - 2;
}
