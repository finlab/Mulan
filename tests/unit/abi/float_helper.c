#include <stdint.h>

typedef struct {
    float a;
    float b;
} F2;

typedef struct {
    double a;
    double b;
} D2;

typedef struct {
    double d;
    long i;
} DI;

typedef struct {
    long i;
    double d;
} ID;

typedef struct {
    float a;
    float b;
    float c;
} F3;

float f2_sum(F2 v) { return v.a + v.b; }
F2 f2_make(float a, float b) { F2 v = {a, b}; return v; }

double d2_sum(D2 v) { return v.a + v.b; }
D2 d2_make(double a, double b) { D2 v = {a, b}; return v; }

double di_sum(DI v) { return v.d + (double)v.i; }
DI di_make(double d, long i) { DI v = {d, i}; return v; }

double id_sum(ID v) { return (double)v.i + v.d; }
ID id_make(long i, double d) { ID v = {i, d}; return v; }

float f3_sum(F3 v) { return v.a + v.b + v.c; }
F3 f3_make(float a, float b, float c) { F3 v = {a, b, c}; return v; }

typedef struct {
    long a;
    long b;
    long c;
} S3;

long s3_sum(S3 v) { return v.a + v.b + v.c; }
S3 s3_make(long a, long b, long c) { S3 v = {a, b, c}; return v; }