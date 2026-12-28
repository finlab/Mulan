export int counter = 7;
export double ratio = 1.5;
export bool flag = true;

int main() {
    // SAFETY: single-threaded access to exported globals
    unsafe {
        int checked = if flag { 1 } else { 0 };
        int ratio_ok = if ratio > 1.4 { 1 } else { 0 };
        return counter - 7 + checked + ratio_ok - 2;
    }
}
