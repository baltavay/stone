def fib(n : Int64) : Int64
  return n if n < 2
  fib(n - 1) + fib(n - 2)
end

def sieve(n : Int64) : Int64
  flags = Array(Int64).new(n + 1, 0_i64)
  i = 0_i64
  while i <= n
    flags[i] = 1_i64
    i += 1
  end
  flags[0] = 0_i64
  flags[1] = 0_i64

  p = 2_i64
  while p * p <= n
    if flags[p] == 1_i64
      j = p * p
      while j <= n
        flags[j] = 0_i64
        j += p
      end
    end
    p += 1
  end

  count = 0_i64
  k = 0_i64
  while k <= n
    count += 1 if flags[k] == 1_i64
    k += 1
  end
  count
end

def matmul(n : Int64) : Int64
  size = n * n
  a = Array(Int64).new(size, 0_i64)
  b = Array(Int64).new(size, 0_i64)
  c = Array(Int64).new(size, 0_i64)
  i = 0_i64
  while i < size
    a[i] = (i * 7 + 3) % 97
    b[i] = (i * 11 + 5) % 89
    i += 1
  end

  i = 0_i64
  while i < n
    row = i * n
    j = 0_i64
    while j < n
      sum = 0_i64
      k = 0_i64
      while k < n
        sum += a[row + k] * b[k * n + j]
        k += 1
      end
      c[row + j] = sum
      j += 1
    end
    i += 1
  end

  total = 0_i64
  idx = 0_i64
  while idx < size
    total += c[idx]
    idx += 1
  end
  total
end

def partition(a : Array(Int64), lo : Int64, hi : Int64) : Int64
  pivot = a[hi]
  i = lo
  j = lo
  while j < hi
    if a[j] < pivot
      tmp = a[i]
      a[i] = a[j]
      a[j] = tmp
      i += 1
    end
    j += 1
  end
  tmp = a[i]
  a[i] = a[hi]
  a[hi] = tmp
  i
end

def qsort(a : Array(Int64), lo : Int64, hi : Int64) : Nil
  if lo < hi
    p = partition(a, lo, hi)
    qsort(a, lo, p - 1)
    qsort(a, p + 1, hi)
  end
end

def sort_bench(n : Int64) : Int64
  a = Array(Int64).new(n, 0_i64)
  x = 123456789_i64
  i = 0_i64
  while i < n
    x = (x * 1103515245_i64 + 12345_i64) % 2147483648_i64
    a[i] = x
    i += 1
  end
  qsort(a, 0_i64, n - 1)

  total = 0_i64
  i = 0_i64
  while i < n
    total += (a[i] % 1000_i64) * (i % 17_i64)
    i += 1
  end
  total + a[0] + a[n - 1]
end

workload = ENV["BENCH"]? || ""
result = case workload
         when "fib"    then fib(40_i64)
         when "sieve"  then sieve(20000000_i64)
         when "matmul" then matmul(500_i64)
         when "qsort"  then sort_bench(2000000_i64)
         else
           exit 2
         end
puts result
