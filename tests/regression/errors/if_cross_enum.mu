// `#if` follows the language enum rules: values compare only with the same enum type.
unit if_cross_enum;
use std.comptime;

int main() {
    #if target_os == Endianness.Little {
        return 1;
    }
    return 0;
}
