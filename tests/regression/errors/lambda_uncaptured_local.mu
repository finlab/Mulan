unit lambda_uncaptured_local;

int main() {
    int x = 1;
    auto f = lambda () => x;
    return f();
}
