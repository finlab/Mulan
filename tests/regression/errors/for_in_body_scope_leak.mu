// for_in_body_scope_leak — a loop-body local declared in a for-in body is not visible after
// the loop (05 S05.2.R04.5; the body is a block scope).
unit for_in_body_scope_leak;

int main() {
    for k in 0..2 {
        int item = k as int;
    }
    return item;
}
