unit error_root_removed;

const class LegacyException : Error {}

int main() {
    try {
        throw new LegacyException();
    } catch (Error e) {
        return 1;
    }
    return 0;
}
