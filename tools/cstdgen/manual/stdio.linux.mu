// glibc exposes stdin/stdout/stderr as data symbols; bind them directly.
    public extern FILE* stdin;
    public extern FILE* stdout;
    public extern FILE* stderr;