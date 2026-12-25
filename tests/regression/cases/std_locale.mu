unit std_locale;

use cstd.stdio;
use std.locale;

bool check_locale(Locale value, String tag, String language, String script,
                  String region) {
    if value.tag() != tag { return false; }
    if value.language() != language { return false; }
    if value.script() != script { return false; }
    if value.region() != region { return false; }
    return true;
}

int check_parsing() {
    Result<Locale, LocaleParseError> parsed = Locale.parse("de-DE");
    if parsed.is_err() { return 1; }
    const Locale de_de = parsed.unwrap();
    if not check_locale(de_de, "de-DE", "de", "", "DE") { return 2; }
    if de_de.is_invariant() { return 3; }

    parsed = Locale.parse("zh-Hant-TW");
    if parsed.is_err() { return 4; }
    const Locale zh_tw = parsed.unwrap();
    if not check_locale(zh_tw, "zh-Hant-TW", "zh", "Hant", "TW") { return 5; }

    parsed = Locale.parse("sr-latn-rs");
    if parsed.is_err() { return 6; }
    const Locale sr_latn = parsed.unwrap();
    if not check_locale(sr_latn, "sr-Latn-RS", "sr", "Latn", "RS") { return 7; }

    parsed = Locale.parse("es-419");
    if parsed.is_err() { return 8; }
    const Locale es_419 = parsed.unwrap();
    if not check_locale(es_419, "es-419", "es", "", "419") { return 9; }

    parsed = Locale.parse("en-us");
    if parsed.is_err() { return 10; }
    if not check_locale(parsed.unwrap(), "en-US", "en", "", "US") { return 11; }

    parsed = Locale.parse("und");
    if parsed.is_err() { return 12; }
    const Locale root = parsed.unwrap();
    if not root.is_invariant() { return 13; }
    if root.tag() != "und" { return 14; }
    if Locale.invariant().parent().is_some() { return 15; }

    Option<Locale> parent = de_de.parent();
    if parent.is_none() { return 16; }
    const Locale de = parent.unwrap();
    if de.tag() != "de" or de.is_invariant() { return 17; }
    if de.parent().unwrap().tag() != "und" { return 18; }

    Option<Locale> step = zh_tw.parent();
    if step.is_none() or step.unwrap().tag() != "zh-Hant" { return 19; }
    step = step.unwrap().parent();
    if step.is_none() or step.unwrap().tag() != "zh" { return 20; }

    parsed = Locale.parse("");
    if parsed.is_ok() or parsed.unwrap_error().byte_offset != 0 { return 21; }
    parsed = Locale.parse("e");
    if parsed.is_ok() { return 22; }
    parsed = Locale.parse("en-");
    if parsed.is_ok() or parsed.unwrap_error().byte_offset != 2 { return 23; }
    parsed = Locale.parse("en--US");
    if parsed.is_ok() { return 24; }
    parsed = Locale.parse("en-USA");
    if parsed.is_ok() { return 25; }
    parsed = Locale.parse("en-US-x");
    if parsed.is_ok() { return 26; }
    parsed = Locale.parse("12");
    if parsed.is_ok() { return 27; }
    parsed = Locale.parse("und-US");
    if parsed.is_ok() { return 28; }
    return 0;
}

int check_generic_case() {
    const Locale root = Locale.invariant();
    if root.to_lower("I\u{0130}\u{0131}i") != "ii\u{0307}\u{0131}i" { return 1; }
    if root.to_upper("\u{00DF}") != "SS" { return 2; }
    if root.to_lower("\u{039F}\u{03A3}") != "\u{03BF}\u{03C2}" { return 3; }
    if root.to_upper("\u{01F0}") != "J\u{030C}" { return 4; }
    return 0;
}

int check_turkic_case() {
    Result<Locale, LocaleParseError> parsed = Locale.parse("tr");
    if parsed.is_err() { return 1; }
    const Locale tr = parsed.unwrap();
    if tr.to_lower("I") != "\u{0131}" { return 2; }
    if tr.to_lower("i") != "i" { return 3; }
    if tr.to_lower("\u{0130}") != "i" { return 4; }
    if tr.to_lower("\u{0131}") != "\u{0131}" { return 5; }
    if tr.to_lower("I\u{0307}") != "i" { return 6; }
    if tr.to_lower("I\u{0301}") != "\u{0131}\u{0301}" { return 7; }
    if tr.to_lower("I\u{0307}\u{0301}") != "i\u{0301}" { return 8; }
    if tr.to_lower("I\u{0323}\u{0307}") != "i\u{0323}" { return 9; }
    if tr.to_lower("I\u{0301}\u{0307}") != "\u{0131}\u{0301}\u{0307}" { return 10; }
    if tr.to_lower("I\u{0130}\u{0131}i") != "\u{0131}i\u{0131}i" { return 11; }
    if tr.to_lower("\u{0130}stanbul") != "istanbul" { return 12; }
    if tr.to_lower("\u{039F}\u{03A3}") != "\u{03BF}\u{03C2}" { return 13; }

    if tr.to_upper("i") != "\u{0130}" { return 14; }
    if tr.to_upper("I") != "I" { return 15; }
    if tr.to_upper("\u{0131}") != "I" { return 16; }
    if tr.to_upper("\u{0130}") != "\u{0130}" { return 17; }
    if tr.to_upper("i\u{0307}") != "\u{0130}\u{0307}" { return 18; }
    if tr.to_upper("istanbul") != "\u{0130}STANBUL" { return 19; }
    if tr.to_title("i") != "\u{0130}" { return 20; }
    if tr.to_title("I") != "I" { return 21; }
    if tr.to_title("\u{0131}") != "I" { return 22; }

    parsed = Locale.parse("az");
    if parsed.is_err() { return 23; }
    const Locale az = parsed.unwrap();
    if az.to_lower("I\u{0130}") != "\u{0131}i" { return 24; }
    if az.to_upper("i") != "\u{0130}" { return 25; }
    return 0;
}

int check_lithuanian_case() {
    Result<Locale, LocaleParseError> parsed = Locale.parse("lt");
    if parsed.is_err() { return 1; }
    const Locale lt = parsed.unwrap();
    if lt.to_lower("I") != "i" { return 2; }
    if lt.to_lower("I\u{0301}") != "i\u{0307}\u{0301}" { return 3; }
    if lt.to_lower("J\u{0301}") != "j\u{0307}\u{0301}" { return 4; }
    if lt.to_lower("\u{012E}\u{0301}") != "\u{012F}\u{0307}\u{0301}" { return 5; }
    if lt.to_lower("I\u{0323}") != "i\u{0323}" { return 6; }
    if lt.to_lower("I\u{0323}\u{0301}") != "i\u{0307}\u{0323}\u{0301}" { return 7; }
    if lt.to_lower("Ia\u{0301}") != "ia\u{0301}" { return 8; }
    if lt.to_lower("\u{00CC}") != "i\u{0307}\u{0300}" { return 9; }
    if lt.to_lower("\u{00CD}") != "i\u{0307}\u{0301}" { return 10; }
    if lt.to_lower("\u{0128}") != "i\u{0307}\u{0303}" { return 11; }

    if lt.to_upper("i\u{0307}") != "I" { return 12; }
    if lt.to_title("i\u{0307}") != "I" { return 13; }
    if lt.to_upper("i\u{0301}\u{0307}") != "I\u{0301}\u{0307}" { return 14; }
    if lt.to_upper("i\u{0323}\u{0307}") != "I\u{0323}" { return 15; }
    if lt.to_upper("ia\u{0307}") != "IA\u{0307}" { return 16; }
    if lt.to_upper("j\u{0307}") != "J" { return 17; }
    return 0;
}

int check_malformed() {
    byte[] malformed = [0xC3 as byte, 0x28 as byte];
    String bad = "";
    // SAFETY: the test only checks that locale operations reject malformed bytes.
    unsafe { bad = String.from_bytes_unchecked(malformed); }
    Result<Locale, LocaleParseError> parsed = Locale.parse("tr");
    if parsed.is_err() { return 1; }
    const Locale tr = parsed.unwrap();
    bool rejected = false;
    try { String s = tr.to_lower(bad); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 2; }
    rejected = false;
    const Locale root = Locale.invariant();
    try { String s = root.to_upper(bad); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 3; }
    return 0;
}

int main() {
    int code = check_parsing();
    if code != 0 { return code; }
    code = check_generic_case();
    if code != 0 { return code * 100 + 1; }
    code = check_turkic_case();
    if code != 0 { return code * 100 + 2; }
    code = check_lithuanian_case();
    if code != 0 { return code * 100 + 3; }
    code = check_malformed();
    if code != 0 { return code * 100 + 4; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"locale ok"); }
    return 0;
}
