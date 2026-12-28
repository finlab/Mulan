unit iface_result_struct_payload;

use cstd.stdio;

// Regression: an interface method whose return type instantiates a Result whose error is a
// struct must be usable for Ok/Err construction afterwards (the variant instance used to be
// cached while the payload aggregate layout was still pending, leaving no alternatives).
struct ErrInfo {
public:
    public const int code;
}

interface IThing {
    Result<Option<String>, ErrInfo> name();
}

class Thing : IThing {
public:
    public Result<Option<String>, ErrInfo> name() {
        return Ok(Some("thing"));
    }
}

Result<Option<String>, ErrInfo> make_name() {
    return Ok(Some("made"));
}

int main() {
    Thing t = new Thing();
    match t.name() {
        Ok(Some(s)): { if s != "thing" { return 1; } }
        Ok(None): { return 2; }
        Err(_): { return 3; }
    }
    match make_name() {
        Ok(Some(s)): { if s != "made" { return 4; } }
        Ok(None): { return 5; }
        Err(_): { return 6; }
    }
    // Fail path also constructs Err with the struct payload.
    Result<int, ErrInfo> bad = Err(ErrInfo(code = 7));
    match bad {
        Ok(_): { return 7; }
        Err(e): { if e.code != 7 { return 8; } }
    }
    // SAFETY: the regression driver writes stdout through C stdio.
    unsafe { puts(c"iface_result_struct_payload ok"); }
    return 0;
}
