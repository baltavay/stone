use std::env;

fn fib(n: i64) -> i64 {
    if n < 2 {
        return n;
    }
    fib(n - 1) + fib(n - 2)
}

fn sieve(n: i64) -> i64 {
    let mut flags = vec![1i64; (n + 1) as usize];
    flags[0] = 0;
    flags[1] = 0;

    let mut p: i64 = 2;
    while p * p <= n {
        if flags[p as usize] == 1 {
            let mut j = p * p;
            while j <= n {
                flags[j as usize] = 0;
                j += p;
            }
        }
        p += 1;
    }

    let mut count: i64 = 0;
    let mut k: i64 = 0;
    while k <= n {
        if flags[k as usize] == 1 {
            count += 1;
        }
        k += 1;
    }
    count
}

fn matmul(n: i64) -> i64 {
    let size = (n * n) as usize;
    let mut a = vec![0i64; size];
    let mut b = vec![0i64; size];
    let mut c = vec![0i64; size];
    let mut i: i64 = 0;
    while i < n * n {
        a[i as usize] = (i * 7 + 3) % 97;
        b[i as usize] = (i * 11 + 5) % 89;
        i += 1;
    }

    i = 0;
    while i < n {
        let row = i * n;
        let mut j: i64 = 0;
        while j < n {
            let mut sum: i64 = 0;
            let mut k: i64 = 0;
            while k < n {
                sum += a[(row + k) as usize] * b[(k * n + j) as usize];
                k += 1;
            }
            c[(row + j) as usize] = sum;
            j += 1;
        }
        i += 1;
    }

    let mut total: i64 = 0;
    let mut idx: i64 = 0;
    while idx < n * n {
        total += c[idx as usize];
        idx += 1;
    }
    total
}

fn partition(a: &mut [i64], lo: i64, hi: i64) -> i64 {
    let pivot = a[hi as usize];
    let mut i = lo;
    let mut j = lo;
    while j < hi {
        if a[j as usize] < pivot {
            a.swap(i as usize, j as usize);
            i += 1;
        }
        j += 1;
    }
    a.swap(i as usize, hi as usize);
    i
}

fn qsort(a: &mut [i64], lo: i64, hi: i64) {
    if lo < hi {
        let p = partition(a, lo, hi);
        qsort(a, lo, p - 1);
        qsort(a, p + 1, hi);
    }
}

fn sort_bench(n: i64) -> i64 {
    let mut a = vec![0i64; n as usize];
    let mut x: i64 = 123456789;
    let mut i: i64 = 0;
    while i < n {
        x = (x * 1103515245 + 12345) % 2147483648;
        a[i as usize] = x;
        i += 1;
    }
    qsort(&mut a, 0, n - 1);

    let mut total: i64 = 0;
    i = 0;
    while i < n {
        total += (a[i as usize] % 1000) * (i % 17);
        i += 1;
    }
    total + a[0] + a[(n - 1) as usize]
}

fn main() {
    let workload = env::var("BENCH").unwrap_or_default();
    let result = match workload.as_str() {
        "fib" => fib(40),
        "sieve" => sieve(20000000),
        "matmul" => matmul(500),
        "qsort" => sort_bench(2000000),
        _ => std::process::exit(2),
    };
    println!("{}", result);
}
