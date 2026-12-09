unit para_continue;

// S16.2.R01.3: a `continue` cannot leave a `para` section.
int main() {
    int i = 0;
    while i < 1 {
        para { { continue; } }
        i += 1;
    }
    return 0;
}
