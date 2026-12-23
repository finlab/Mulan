#include <stdint.h>
#include <stddef.h>

typedef struct { int x; int y; } P;
typedef enum { Red = 1, Green = 2, Blue = 3 } Color;
typedef union { int i; float f; } U;
typedef union { unsigned char raw[3]; } U3;
typedef union { unsigned char raw[5]; } U5;
typedef struct { int a; int b; int c; int d; } Big;
typedef unsigned char SmallColor;

extern int mulan_add(int, int);
extern int mulan_counter;
extern U3 mulan_make_u3(int);
extern int mulan_read_u3(U3);
extern U5 mulan_make_u5(int);
extern int mulan_read_u5(U5);
extern SmallColor mulan_small_next(SmallColor);

int c_add(int a, int b) { return a + b; }
long long c_labs(long long v) { return v < 0 ? -v : v; }
double c_half(double v) { return v / 2.0; }
unsigned long long c_len(char* s) { unsigned long long n = 0; while (s[n]) n++; return n; }
#include <stdio.h>
#include <stdio.h>
int c_p_sum(P p) { printf("c_p_sum got x=%d y=%d size=%d\n", p.x, p.y, (int)sizeof(P)); return p.x + p.y; }
Color c_next(Color c) { return c == Red ? Green : Blue; }
SmallColor c_small_next(SmallColor c) {
    return c == (SmallColor)200 ? (SmallColor)201 : (SmallColor)0;
}
int c_small_sum(SmallColor a, SmallColor b) { return (int)a + (int)b; }
int c_call_mulan_small(void) { return (int)mulan_small_next((SmallColor)200); }
U c_make_u(int i) { U u; u.i = i; return u; }
U3 c_make_u3(int i) { U3 u; u.raw[0] = (unsigned char)i; u.raw[1] = 1; u.raw[2] = 2; return u; }
int c_read_u3(U3 u) { return u.raw[0] + u.raw[1] + u.raw[2]; }
U5 c_make_u5(int i) {
    U5 u; u.raw[0] = (unsigned char)i; u.raw[1] = 1; u.raw[2] = 2; u.raw[3] = 3; u.raw[4] = 4;
    return u;
}
int c_read_u5(U5 u) {
    return u.raw[0] + u.raw[1] + u.raw[2] + u.raw[3] + u.raw[4];
}
int c_call_mulan_odd(void) {
    U3 a = mulan_make_u3(11);
    U5 b = mulan_make_u5(12);
    return mulan_read_u3(a) + mulan_read_u5(b);
}
int c_read_export(void) { return mulan_counter; }

void c_sort(int* data, unsigned long long n, int (*cmp)(void*, void*)) {
    for (unsigned long long i = 0; i + 1 < n; ++i)
        for (unsigned long long j = 0; j + 1 < n - i; ++j)
            if (cmp(&data[j], &data[j + 1]) > 0) {
                int t = data[j];
                data[j] = data[j + 1];
                data[j + 1] = t;
            }
}

int c_call_mulan_add(void) { return mulan_add(20, 22); }
int c_big_sum(Big b) { return b.a + b.b + b.c + b.d; }
Big c_make_big(int seed) { Big b; b.a = seed; b.b = seed + 1; b.c = seed + 2; b.d = seed + 3; return b; }

#include <stdarg.h>

int c_cb_sum(P p, int k) { return p.x + p.y + k; }
typedef int (*sum_cb_t)(P, int);
sum_cb_t c_get_cb(void) { return c_cb_sum; }

Big c_cb_big(int seed) { return c_make_big(seed); }
typedef Big (*make_cb_t)(int);
make_cb_t c_get_make(void) { return c_cb_big; }

typedef Big (*big_cb_t)(Big);
Big c_call_big_cb(big_cb_t f, Big x) { return f(x); }

int c_vararg_struct_sum(int n, ...) {
    va_list ap;
    va_start(ap, n);
    int total = 0;
    for (int i = 0; i < n; ++i) {
        P p = va_arg(ap, P);
        total += p.x + p.y;
    }
    va_end(ap);
    return total;
}

#pragma pack(push,1)
typedef struct { unsigned char a; long long b; unsigned char c; } PackedP;
#pragma pack(pop)
typedef union { int i; float f; } PU;

int cp_sum(PackedP p) { return p.a + (int)p.b + p.c; }
int cp_cb(PackedP p, int k) { return p.a + (int)p.b + p.c + k; }
typedef int (*pcb)(PackedP, int);
pcb c_get_pcb(void) { return cp_cb; }

PU pu_make(int i) { PU u; u.i = i; return u; }
PU pu_cb(PU u, int k) { PU r; r.i = u.i + k; return r; }
typedef PU (*pucb)(PU, int);
pucb c_get_pucb(void) { return pu_cb; }
