struct S {
    int v;
}

void copy_only<T: copyable(T)>(T value) { }
void move_only<T: movable(T)>(T value) { }
void pod_only<T: is_pod(T)>(T value) { }
void nothrow_move<T: nothrow_moveable(T)>(T value) { }
void nothrow_default<T: nothrow_default(T)>(T value) { }
void nothrow_assign<T: nothrow_assignable(T)>(T value) { }
void value_only<T: is_value(T)>(T value) { }
void reference_only<T: is_reference(T)>(T value) { }
void send_only<T: sendable(T)>(T value) { }
void share_only<T: shareable(T)>(T value) { }

int main() {
    S s = S(1);
    copy_only(s);
    move_only(s);
    pod_only(s);
    nothrow_move(s);
    nothrow_default(s);
    nothrow_assign(s);
    value_only(s);
    send_only(s);
    share_only(s);
    int[] a = [1, 2];
    reference_only(a);
    return 0;
}