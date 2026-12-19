const std = @import("std");

fn fib(n: i64) i64 {
    if (n < 2) return n;
    return fib(n - 1) + fib(n - 2);
}

fn sieve(allocator: std.mem.Allocator, n: i64) !i64 {
    const flags = try allocator.alloc(i64, @intCast(n + 1));
    defer allocator.free(flags);
    @memset(flags, 0);

    var i: i64 = 0;
    while (i <= n) : (i += 1) {
        flags[@intCast(i)] = 1;
    }
    flags[0] = 0;
    flags[1] = 0;

    var p: i64 = 2;
    while (p * p <= n) : (p += 1) {
        if (flags[@intCast(p)] == 1) {
            var j: i64 = p * p;
            while (j <= n) : (j += p) {
                flags[@intCast(j)] = 0;
            }
        }
    }

    var count: i64 = 0;
    var k: i64 = 0;
    while (k <= n) : (k += 1) {
        if (flags[@intCast(k)] == 1) count += 1;
    }
    return count;
}

fn matmul(allocator: std.mem.Allocator, n: i64) !i64 {
    const size: usize = @intCast(n * n);
    const a = try allocator.alloc(i64, size);
    defer allocator.free(a);
    const b = try allocator.alloc(i64, size);
    defer allocator.free(b);
    const c = try allocator.alloc(i64, size);
    defer allocator.free(c);

    var i: i64 = 0;
    while (i < n * n) : (i += 1) {
        a[@intCast(i)] = @rem(i * 7 + 3, 97);
        b[@intCast(i)] = @rem(i * 11 + 5, 89);
        c[@intCast(i)] = 0;
    }

    i = 0;
    while (i < n) : (i += 1) {
        const row = i * n;
        var j: i64 = 0;
        while (j < n) : (j += 1) {
            var sum: i64 = 0;
            var k: i64 = 0;
            while (k < n) : (k += 1) {
                sum += a[@intCast(row + k)] * b[@intCast(k * n + j)];
            }
            c[@intCast(row + j)] = sum;
        }
    }

    var total: i64 = 0;
    var idx: i64 = 0;
    while (idx < n * n) : (idx += 1) {
        total += c[@intCast(idx)];
    }
    return total;
}

fn partition(a: []i64, lo: i64, hi: i64) i64 {
    const pivot = a[@intCast(hi)];
    var i = lo;
    var j = lo;
    while (j < hi) : (j += 1) {
        if (a[@intCast(j)] < pivot) {
            const tmp = a[@intCast(i)];
            a[@intCast(i)] = a[@intCast(j)];
            a[@intCast(j)] = tmp;
            i += 1;
        }
    }
    const tmp = a[@intCast(i)];
    a[@intCast(i)] = a[@intCast(hi)];
    a[@intCast(hi)] = tmp;
    return i;
}

fn qsort(a: []i64, lo: i64, hi: i64) void {
    if (lo < hi) {
        const p = partition(a, lo, hi);
        qsort(a, lo, p - 1);
        qsort(a, p + 1, hi);
    }
}

fn sortBench(allocator: std.mem.Allocator, n: i64) !i64 {
    const a = try allocator.alloc(i64, @intCast(n));
    defer allocator.free(a);

    var x: i64 = 123456789;
    var i: i64 = 0;
    while (i < n) : (i += 1) {
        x = @rem(x * 1103515245 + 12345, 2147483648);
        a[@intCast(i)] = x;
    }
    qsort(a, 0, n - 1);

    var total: i64 = 0;
    i = 0;
    while (i < n) : (i += 1) {
        total += @rem(a[@intCast(i)], 1000) * @rem(i, 17);
    }
    return total + a[0] + a[@intCast(n - 1)];
}

pub fn main() !void {
    var gpa = std.heap.GeneralPurposeAllocator(.{}){};
    defer _ = gpa.deinit();
    const allocator = gpa.allocator();
    const workload = std.process.getEnvVarOwned(allocator, "BENCH") catch return;
    defer allocator.free(workload);

    const result: i64 = if (std.mem.eql(u8, workload, "fib"))
        fib(40)
    else if (std.mem.eql(u8, workload, "sieve"))
        try sieve(allocator, 20000000)
    else if (std.mem.eql(u8, workload, "matmul"))
        try matmul(allocator, 500)
    else if (std.mem.eql(u8, workload, "qsort"))
        try sortBench(allocator, 2000000)
    else
        return;

    var buf: [64]u8 = undefined;
    const line = try std.fmt.bufPrint(&buf, "{d}\n", .{result});
    try std.fs.File.stdout().writeAll(line);
}
