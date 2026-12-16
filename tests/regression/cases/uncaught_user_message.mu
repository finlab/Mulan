unit uncaught_user_message;

const class MyError : Exception {
    public const String message;
    MyError(String m) : message(m) { }
}

int main() {
    // SAFETY: deliberately leaves an exception uncaught.
    unsafe { throw new MyError("boom"); }
}
