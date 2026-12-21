struct S {
    int v;
}

void copy_only<T>(T value) where T: copyable(T) { }
void move_only<T>(T value) where T: movable(T) { }
void pod_only<T>(T value) where T: is_pod(T) { }
void nothrow_move<T>(T value) where T: nothrow_moveable(T) { }
void nothrow_default<T>(T value) where T: nothrow_default(T) { }
void nothrow_assign<T>(T value) where T: nothrow_assignable(T) { }
void value_only<T>(T value) where T: is_value(T) { }
void reference_only<T>(T value) where T: is_reference(T) { }
void send_only<T>(T value) where T: sendable(T) { }
void share_only<T>(T value) where T: shareable(T) { }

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