public unit;

// S18.5.R12: compiler-recognized assertion helpers. The compiler validates these exact
// declarations, injects the call-site SourceLocation, and erases debug_assert in release.

public struct SourceLocation {
    const String file;
    const isize line;
    const isize column;
}

public const class AssertionException : Exception {
public:
    const String message;
    const SourceLocation source;

    AssertionException(String message, SourceLocation source)
        : message(message), source(source) {
    }
}

private String __assert_message(String prefix, String message) {
    if message.length() == 0 {
        return prefix;
    }
    return prefix + ": " + message;
}

public builtin void assert(bool condition, String message = "");
public builtin void debug_assert(bool condition, String message = "");
