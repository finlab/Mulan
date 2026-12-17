unit batch_lambda_interface_395;
interface I { int value() const; }
class A : I { public int value() const { return 3; } }
int main() {
    dynamic I i = new A();
    auto f = lambda [i] () => i.value();
    return f() - 3;
}
