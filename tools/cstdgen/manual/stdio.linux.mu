// glibc exposes stdin/stdout/stderr as data symbols; bind them directly.
    extern FILE* stdin;
    extern FILE* stdout;
    extern FILE* stderr;