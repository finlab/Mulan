unit dtor_exception_state_message;

const class Outer : Exception {
    public const String message;
    Outer(String m) : message(m) { }
}

const class Inner : Exception {
    public const String message;
    Inner(String m) : message(m) { }
}

class G {
    ~G() {
        try {
            // SAFETY: deliberate inner exception caught inside the destructor.
            unsafe { throw new Inner("inner"); }
        } catch (Inner e) {
        }
    }
}

void boom() {
    G g = new G();
    // SAFETY: deliberate throw while g is live.
    unsafe { throw new Outer("outer"); }
}

int main() {
    boom();
    return 0;
}