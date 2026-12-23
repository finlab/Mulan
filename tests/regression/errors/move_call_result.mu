unit move_call_result;

// `move` needs a place; a call result is a temporary value.
int f() { return 1; }

int main() {
    int x = move f();
    return x;
}
