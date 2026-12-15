extern int snprintf(char* buffer, usize count, char* format, ...);

int main() {
    char[8] buf = [0, 0, 0, 0, 0, 0, 0, 0];
    char[3] fmt = [37, 100, 0];
    // SAFETY: buffer is large enough and fmt is a NUL-terminated "%d"
    unsafe {
        int n = snprintf(&buf[0], 8, &fmt[0], 42);
        if (n != 2) {
            return 1;
        }
    }
    return (buf[0] as int) + (buf[1] as int) - 52 - 50;
}
