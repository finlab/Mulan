unit std_unicode_props;

use cstd.stdio;
use std.unicode;

int main() {
    UnicodeVersion version = unicode_version();
    if version.major != 15 or version.minor != 0 or version.patch != 0 or
       UNICODE_VERSION_MAJOR != 15 or UNICODE_VERSION_MINOR != 0 or
       UNICODE_VERSION_PATCH != 0 {
        return 1;
    }

    if category(0x41) != GeneralCategory.UppercaseLetter or
       category(0x61) != GeneralCategory.LowercaseLetter or
       category(0x01C5) != GeneralCategory.TitlecaseLetter or
       category(0x02B0) != GeneralCategory.ModifierLetter or
       category(0x4E2D) != GeneralCategory.OtherLetter or
       category(0x0301) != GeneralCategory.NonspacingMark or
       category(0x0903) != GeneralCategory.SpacingMark or
       category(0x20DD) != GeneralCategory.EnclosingMark or
       category(0x31) != GeneralCategory.DecimalNumber or
       category(0x2160) != GeneralCategory.LetterNumber or
       category(0x00B2) != GeneralCategory.OtherNumber {
        return 2;
    }
    if category(0x5F) != GeneralCategory.ConnectorPunctuation or
       category(0x2D) != GeneralCategory.DashPunctuation or
       category(0x28) != GeneralCategory.OpenPunctuation or
       category(0x29) != GeneralCategory.ClosePunctuation or
       category(0x2018) != GeneralCategory.InitialPunctuation or
       category(0x2019) != GeneralCategory.FinalPunctuation or
       category(0x2E) != GeneralCategory.OtherPunctuation or
       category(0x2B) != GeneralCategory.MathSymbol or
       category(0x24) != GeneralCategory.CurrencySymbol or
       category(0x5E) != GeneralCategory.ModifierSymbol or
       category(0x1F600) != GeneralCategory.OtherSymbol {
        return 3;
    }
    if category(0x20) != GeneralCategory.SpaceSeparator or
       category(0x2028) != GeneralCategory.LineSeparator or
       category(0x2029) != GeneralCategory.ParagraphSeparator or
       category(0x09) != GeneralCategory.Control or
       category(0x200B) != GeneralCategory.Format or
       category(0xD800) != GeneralCategory.Surrogate or
       category(0xE000) != GeneralCategory.PrivateUse or
       category(0x0378) != GeneralCategory.Unassigned or
       category(0x10FFFF) != GeneralCategory.Unassigned {
        return 4;
    }

    if not is_letter(0x4E2D) or is_letter(0x31) or is_letter(0x0301) { return 5; }
    if not is_uppercase(0x41) or is_uppercase(0x61) or
       not is_lowercase(0x61) or is_lowercase(0x41) or
       not is_titlecase(0x01C5) or is_titlecase(0x41) {
        return 6;
    }
    if not is_mark(0x0301) or not is_mark(0x0903) or not is_mark(0x20DD) or
       is_mark(0x41) {
        return 7;
    }
    if not is_digit(0x31) or not is_digit(0x0661) or is_digit(0x00B2) or
       not is_number(0x00B2) or not is_number(0x2160) or
       not is_alphanumeric(0x4E2D) or not is_alphanumeric(0x31) or
       is_alphanumeric(0x2E) {
        return 8;
    }
    if not is_punctuation(0x2E) or not is_symbol(0x24) or
       not is_separator(0x20) or not is_control(0x09) or
       not is_format(0x200B) or is_format(0x41) {
        return 9;
    }
    if not is_ascii(0x7F) or is_ascii(0x80) { return 10; }

    if not is_whitespace(0x09) or not is_whitespace(0x0D) or
       not is_whitespace(0x20) or not is_whitespace(0x85) or
       not is_whitespace(0xA0) or not is_whitespace(0x1680) or
       not is_whitespace(0x2000) or not is_whitespace(0x200A) or
       not is_whitespace(0x2028) or not is_whitespace(0x2029) or
       not is_whitespace(0x202F) or not is_whitespace(0x205F) or
       not is_whitespace(0x3000) {
        return 11;
    }
    if is_whitespace(0x180E) or is_whitespace(0x200B) or is_whitespace(0x41) {
        return 12;
    }

    if combining_class(0x41) != 0 or combining_class(0x0301) != 230 or
       combining_class(0x0327) != 202 or combining_class(0x05B0) != 10 {
        return 13;
    }

    bool rejected = false;
    try { GeneralCategory bad = category(-1); }
    catch (InvalidOperationException e) { rejected = true; }
    if not rejected { return 14; }
    rejected = false;
    try { GeneralCategory bad = category(0x110000); }
    catch (InvalidOperationException e) { rejected = true; }
    if not rejected { return 15; }
    rejected = false;
    try { int bad = combining_class(0x110000); }
    catch (InvalidOperationException e) { rejected = true; }
    if not rejected { return 16; }
    rejected = false;
    try { bool bad = is_ascii(-1); }
    catch (InvalidOperationException e) { rejected = true; }
    if not rejected { return 17; }
    rejected = false;
    try { bool bad = is_ascii(0x110000); }
    catch (InvalidOperationException e) { rejected = true; }
    if not rejected { return 18; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"unicode props ok"); }
    return 0;
}
