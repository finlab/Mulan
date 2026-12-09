unit para_break;

// S16.2.R01.3: a `break` cannot leave a `para` section (its innermost loop is outside).
int main() {
    int i = 0;
    while i < 1 {
        para { { break; } }
        i += 1;
    }
    return 0;
}
