// Darwin declares the isw* and tow* families as macros over __istype, so the
    // clang AST has no FunctionDecl.  The C99 functions are still exported by
    // libSystem; declare the missing ones explicitly.
    extern int iswalnum(wint_t p0);
    extern int iswalpha(wint_t p0);
    extern int iswblank(wint_t p0);
    extern int iswcntrl(wint_t p0);
    extern int iswctype(wint_t p0, wctype_t p1);
    extern int iswdigit(wint_t p0);
    extern int iswgraph(wint_t p0);
    extern int iswlower(wint_t p0);
    extern int iswprint(wint_t p0);
    extern int iswpunct(wint_t p0);
    extern int iswspace(wint_t p0);
    extern int iswupper(wint_t p0);
    extern int iswxdigit(wint_t p0);
    extern wint_t towlower(wint_t p0);
    extern wint_t towupper(wint_t p0);