unit elements_lambda_capture;
int main() { int[2] a = [1, 2]; Elements<int> e = a; auto f = lambda [e]() => e.length(); return 0; }
