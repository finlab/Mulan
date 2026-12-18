unit unit_init_failure_message;

const class Boom : Exception {
    const String message;
    Boom(String m) : message(m) { }
}

String explode() {
    // SAFETY: probe throws during unit initialization.
    unsafe { throw new Boom("boom message"); }
    return "";
}

const String value = explode();

int main() { return 0; }
