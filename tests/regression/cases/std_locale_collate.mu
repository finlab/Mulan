unit std_locale_collate;

use cstd.stdio;
use std.locale;
use std.locale.collate;
use std.collation;

bool before(const Locale locale, String a, String b) {
    return locale.collate(a, b) < 0;
}

int check_root_and_options() {
    const Locale root = Locale.invariant();
    if not before(root, "a", "A") { return 1; }
    if root.collate("a", "A", CollationStrength.Primary) != 0 { return 2; }
    if root.collate("a", "A", CollationStrength.Secondary) != 0 { return 3; }
    if not before(root, "a", "B") { return 4; }
    if root.collate("a", "A", CollationStrength.Tertiary) != -1 { return 5; }
    if root.collate("\u{00E9}", "e\u{0301}", CollationStrength.Identical) != 0 {
        return 6;
    }
    if root.collate("a-b", "ab") != 0 { return 7; }
    if root.collate("a-b", "ab", CollationStrength.Quaternary) != -1 { return 8; }
    if root.collate("a-b", "ab", CollationStrength.Tertiary,
                    CollationAlternate.NonIgnorable) != -1 {
        return 9;
    }
    if root.collate("", "") != 0 { return 10; }
    if root.collate("", "a") != -1 { return 11; }
    if root.collate("a", "") != 1 { return 12; }
    if root.collate("\u{4E00}", "\u{4E01}") != -1 { return 13; }
    return 0;
}

int check_european() {
    Result<Locale, LocaleParseError> parsed = Locale.parse("sv-SE");
    if parsed.is_err() { return 1; }
    const Locale sv = parsed.unwrap();
    if not before(sv, "z", "\u{00E5}") { return 2; }
    if not before(sv, "\u{00E5}", "\u{00E4}") { return 3; }
    if not before(sv, "\u{00E4}", "\u{00F6}") { return 4; }

    parsed = Locale.parse("pl");
    if parsed.is_err() { return 5; }
    const Locale pl = parsed.unwrap();
    if not before(pl, "a", "\u{0105}") { return 6; }
    if not before(pl, "\u{0105}", "b") { return 7; }
    if not before(pl, "c", "\u{0107}") { return 8; }
    if not before(pl, "z", "\u{017A}") { return 9; }
    if not before(pl, "\u{017A}", "\u{017C}") { return 10; }

    parsed = Locale.parse("cs");
    if parsed.is_err() { return 11; }
    const Locale cs = parsed.unwrap();
    if not before(cs, "h", "ch") { return 12; }
    if not before(cs, "ch", "i") { return 13; }
    if not before(cs, "c", "\u{010D}") { return 14; }

    parsed = Locale.parse("hu");
    if parsed.is_err() { return 15; }
    const Locale hu = parsed.unwrap();
    if not before(hu, "c", "cs") { return 16; }
    if not before(hu, "cs", "d") { return 17; }
    if not before(hu, "d", "dz") { return 18; }
    if not before(hu, "dz", "dzs") { return 19; }
    if not before(hu, "dzs", "e") { return 20; }
    if not before(hu, "o", "\u{00F3}") { return 21; }
    if not before(hu, "\u{00F3}", "\u{00F6}") { return 22; }
    if not before(hu, "\u{00F6}", "\u{0151}") { return 23; }

    parsed = Locale.parse("de-AT");
    if parsed.is_err() { return 24; }
    const Locale de = parsed.unwrap();
    if not before(de, "a", "\u{00E4}") { return 25; }
    if not before(de, "\u{00E4}", "b") { return 26; }

    parsed = Locale.parse("nb-NO");
    if parsed.is_err() { return 27; }
    const Locale nb = parsed.unwrap();
    if not before(nb, "z", "\u{00E6}") { return 28; }
    if not before(nb, "\u{00E6}", "\u{00F8}") { return 29; }
    if not before(nb, "\u{00F8}", "\u{00E5}") { return 30; }
    return 0;
}

int check_turkic_and_baltic() {
    Result<Locale, LocaleParseError> parsed = Locale.parse("tr");
    if parsed.is_err() { return 1; }
    const Locale tr = parsed.unwrap();
    if not before(tr, "h", "\u{0131}") { return 2; }
    if not before(tr, "\u{0131}", "i") { return 3; }
    if not before(tr, "i", "j") { return 4; }
    if not before(tr, "i", "\u{0130}") { return 5; }

    parsed = Locale.parse("lt");
    if parsed.is_err() { return 6; }
    const Locale lt = parsed.unwrap();
    if not before(lt, "a", "\u{0105}") { return 7; }
    if not before(lt, "\u{0105}", "b") { return 8; }
    if not before(lt, "c", "\u{010D}") { return 9; }
    if not before(lt, "i", "\u{012F}") { return 10; }
    if not before(lt, "\u{012F}", "y") { return 11; }

    parsed = Locale.parse("es");
    if parsed.is_err() { return 12; }
    const Locale es = parsed.unwrap();
    if not before(es, "n", "\u{00F1}") { return 13; }
    if not before(es, "\u{00F1}", "o") { return 14; }
    return 0;
}

int check_reorder_and_non_latin() {
    Result<Locale, LocaleParseError> parsed = Locale.parse("ru");
    if parsed.is_err() { return 1; }
    const Locale ru = parsed.unwrap();
    if not before(ru, "0", "\u{0430}") { return 2; }
    if not before(ru, "\u{0430}", "a") { return 3; }
    if not before(ru, "\u{0430}", "\u{0431}") { return 4; }
    if before(ru, "\u{0451}", "\u{0435}") { return 5; }

    parsed = Locale.parse("uk");
    if parsed.is_err() { return 6; }
    const Locale uk = parsed.unwrap();
    if not before(uk, "\u{0433}", "\u{0491}") { return 7; }
    if not before(uk, "\u{0491}", "\u{0434}") { return 8; }

    parsed = Locale.parse("ar");
    if parsed.is_err() { return 9; }
    const Locale ar = parsed.unwrap();
    if not before(ar, "\u{0628}", "\u{062A}") { return 10; }
    if not before(ar, "\u{0629}", "\u{062A}") { return 11; }
    if not before(ar, "\u{0623}", "\u{0627}") { return 12; }

    parsed = Locale.parse("fa");
    if parsed.is_err() { return 13; }
    const Locale fa = parsed.unwrap();
    if not before(fa, "\u{06A9}", "\u{06AF}") { return 14; }
    if not before(fa, "\u{0622}", "\u{0627}") { return 15; }

    parsed = Locale.parse("ur");
    if parsed.is_err() { return 16; }
    const Locale ur = parsed.unwrap();
    if not before(ur, "\u{062A}", "\u{0679}") { return 17; }
    if not before(ur, "\u{062F}", "\u{0688}") { return 18; }

    parsed = Locale.parse("hi");
    if parsed.is_err() { return 19; }
    const Locale hi = parsed.unwrap();
    if not before(hi, "\u{0915}", "a") { return 20; }
    if not before(hi, "\u{0915}", "\u{0916}") { return 21; }

    parsed = Locale.parse("th");
    if parsed.is_err() { return 22; }
    const Locale th = parsed.unwrap();
    if not before(th, "\u{0E01}", "\u{0E02}") { return 23; }
    if before(th, "\u{0E44}", "\u{0E01}") { return 24; }

    parsed = Locale.parse("hr");
    if parsed.is_err() { return 25; }
    const Locale hr = parsed.unwrap();
    if not before(hr, "a", "\u{0431}") { return 26; }
    if not before(hr, "c", "\u{010D}") { return 27; }
    if not before(hr, "\u{010D}", "\u{0107}") { return 28; }

    parsed = Locale.parse("sr-Latn");
    if parsed.is_err() { return 29; }
    const Locale sr_latn = parsed.unwrap();
    if not before(sr_latn, "c", "\u{010D}") { return 30; }

    parsed = Locale.parse("fil");
    if parsed.is_err() { return 31; }
    const Locale fil = parsed.unwrap();
    if not before(fil, "n", "\u{00F1}") { return 32; }
    if not before(fil, "\u{00F1}", "ng") { return 33; }
    if not before(fil, "ng", "o") { return 34; }
    return 0;
}

int check_malformed() {
    byte[] malformed = [0xC3 as byte, 0x28 as byte];
    String bad = "";
    // SAFETY: the test only checks that locale collation rejects malformed bytes.
    unsafe { bad = String.from_bytes_unchecked(malformed); }
    const Locale root = Locale.invariant();
    bool rejected = false;
    try { int order = root.collate(bad, "a"); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 1; }
    rejected = false;
    try { int order = root.collate("a", bad); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 2; }
    return 0;
}

int main() {
    int code = check_root_and_options();
    if code != 0 { return code; }
    code = check_european();
    if code != 0 { return code * 100 + 1; }
    code = check_turkic_and_baltic();
    if code != 0 { return code * 100 + 2; }
    code = check_reorder_and_non_latin();
    if code != 0 { return code * 100 + 3; }
    code = check_malformed();
    if code != 0 { return code * 100 + 4; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"locale collate ok"); }
    return 0;
}
