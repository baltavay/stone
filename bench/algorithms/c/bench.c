#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int64_t fib(int64_t n) {
    if (n < 2) return n;
    return fib(n - 1) + fib(n - 2);
}

static int64_t sieve(int64_t n) {
    int64_t *flags = calloc((size_t)(n + 1), sizeof(int64_t));
    if (!flags) return -1;
    for (int64_t i = 0; i <= n; i++) flags[i] = 1;
    flags[0] = 0;
    flags[1] = 0;

    for (int64_t p = 2; p * p <= n; p++) {
        if (flags[p] == 1) {
            for (int64_t j = p * p; j <= n; j += p) flags[j] = 0;
        }
    }

    int64_t count = 0;
    for (int64_t k = 0; k <= n; k++) {
        if (flags[k] == 1) count++;
    }
    free(flags);
    return count;
}

static int64_t matmul(int64_t n) {
    size_t size = (size_t)(n * n);
    int64_t *a = malloc(size * sizeof(int64_t));
    int64_t *b = malloc(size * sizeof(int64_t));
    int64_t *c = malloc(size * sizeof(int64_t));
    if (!a || !b || !c) return -1;

    for (int64_t i = 0; i < n * n; i++) {
        a[i] = (i * 7 + 3) % 97;
        b[i] = (i * 11 + 5) % 89;
        c[i] = 0;
    }

    for (int64_t i = 0; i < n; i++) {
        int64_t row = i * n;
        for (int64_t j = 0; j < n; j++) {
            int64_t sum = 0;
            for (int64_t k = 0; k < n; k++) {
                sum += a[row + k] * b[k * n + j];
            }
            c[row + j] = sum;
        }
    }

    int64_t total = 0;
    for (int64_t idx = 0; idx < n * n; idx++) total += c[idx];
    free(a);
    free(b);
    free(c);
    return total;
}

static int64_t partition(int64_t *a, int64_t lo, int64_t hi) {
    int64_t pivot = a[hi];
    int64_t i = lo;
    for (int64_t j = lo; j < hi; j++) {
        if (a[j] < pivot) {
            int64_t tmp = a[i];
            a[i] = a[j];
            a[j] = tmp;
            i++;
        }
    }
    int64_t tmp = a[i];
    a[i] = a[hi];
    a[hi] = tmp;
    return i;
}

static void qsort_i64(int64_t *a, int64_t lo, int64_t hi) {
    if (lo < hi) {
        int64_t p = partition(a, lo, hi);
        qsort_i64(a, lo, p - 1);
        qsort_i64(a, p + 1, hi);
    }
}

static int64_t sort_bench(int64_t n) {
    int64_t *a = malloc((size_t)n * sizeof(int64_t));
    if (!a) return -1;
    int64_t x = 123456789;
    for (int64_t i = 0; i < n; i++) {
        x = (x * 1103515245LL + 12345) % 2147483648LL;
        a[i] = x;
    }
    qsort_i64(a, 0, n - 1);

    int64_t total = 0;
    for (int64_t i = 0; i < n; i++) {
        total += (a[i] % 1000) * (i % 17);
    }
    int64_t result = total + a[0] + a[n - 1];
    free(a);
    return result;
}

int main(void) {
    const char *workload = getenv("BENCH");
    if (!workload) return 1;

    int64_t result;
    if (strcmp(workload, "fib") == 0) {
        result = fib(40);
    } else if (strcmp(workload, "sieve") == 0) {
        result = sieve(20000000);
    } else if (strcmp(workload, "matmul") == 0) {
        result = matmul(500);
    } else if (strcmp(workload, "qsort") == 0) {
        result = sort_bench(2000000);
    } else {
        return 2;
    }
    printf("%lld\n", (long long)result);
    return 0;
}
