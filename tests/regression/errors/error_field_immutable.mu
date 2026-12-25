unit error_field_immutable;

use std.locale;

int main() {
    LocaleParseError error = LocaleParseError(byte_offset = 1);
    error.byte_offset = 2;
    return 0;
}
