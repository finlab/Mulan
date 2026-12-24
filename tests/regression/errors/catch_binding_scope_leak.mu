// catch_binding_scope_leak — a catch binding is not visible after its clause ends
// (05 S05.2.R04.5).
unit catch_binding_scope_leak;

int main() {
    try {
        throw new InvalidOperationException();
    } catch (Exception err) {
    }
    return err as int;
}
