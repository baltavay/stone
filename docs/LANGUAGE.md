# stone Language Reference (v0)

**stone** (source extension `.stone`, compiler `stonec`) is a statically typed,
ahead-of-time compiled language with Ruby-like surface syntax, Crystal-like garbage-collected
references, modules as the single user-defined type/mixin construct, and compile-time
polymorphism. The backend is tinygen; generated programs are native objects or C99 plus a
small C runtime and Boehm GC.

This document describes both the language design and the exact v0 implemented by `stonec`.
Features that are part of the long-term C-parity target but not yet implemented are listed
in the final Roadmap section and are **not** accepted by the v0 compiler.

---

## 1. Goals and principles

- **Ruby-like syntax:** top-level executable script statements (no `main` required),
  `module`, `def`, `include`, `extend`, `require`, `end`, `#` comments, `@field`,
  `#{...}` interpolation, `puts`.
- **Static and compiled:** every expression and call is resolved at compile time; no runtime
  `eval`, reflection, monkey-patching, or method lookup.
- **One user-defined declaration: `module`.** There is no `class` and no `struct`.
  A module can be a namespace, a behavior mixin, and an instantiable reference object.
- **No inheritance.** Code reuse is composition (`include`), namespaces (`extend`), and
  generics. Polymorphism is static generics/protocols plus tagged unions.
- **GC references like Crystal:** module instances and strings live on a conservative
  non-moving Boehm GC heap. Builtin scalars are unboxed values.
- **tinygen backend:** fast direct native objects for development; C99 output compiled by the
  system C compiler for optimized release builds.
- **C parity is the long-term target** (FFI, C layout, pointers, slices, arrays, atomics,
  varargs and so on). v0 establishes the module/polymorphism/runtime core.

---

## 2. Building and running

Requirements: a C11 compiler, `make`, and Boehm GC (`libgc` / `gc.h`).

```sh
make                     # builds stonec, chips, stone-lsp and runtime.o
./build/stonec examples/hello.stone -o hello
./hello
```

Compiler modes:

| Command | Backend | Notes |
|---|---|---|
| `stonec input.stone -o out` | tinygen native object + `runtime.o` | default; fast compile |
| `stonec --release input.stone -o out` | tinygen C99 → `cc -O2` + `runtime.c` | optimized release |
| `stonec --emit-c input.stone -o out.c` | tinygen C99 only | writes generated C, does not link |
| `stonec --check input.stone` | type-check only | parses, resolves `require`s, type-checks, emits diagnostics, links nothing |
| `stonec --check --json-diagnostics input.stone` | type-check only | same as `--check` but diagnostics are one JSON object per line |
| `stonec --check --library input.stone` | type-check only | allow a library file with no top-level statements/`def main` |
| `stonec --check --override path source input.stone` | type-check only | use `source` instead of disk contents for required file `path` (editor unsaved buffers) |

Rich diagnostics report `file:line:column`, the offending source line, and a caret span;
see §15. `make test` builds everything and runs `./build/stone spec`, which discovers
`spec/**/*_spec.stone` and executes the Crystal-style spec suite. Run specific files with
`./build/stone spec spec/compiler_spec.stone`; `--release`, `--verbose`, `--fail-fast`, and
`-e <pattern>` are supported.

The compiler itself is written in C11 (`compiler/`), vendored tinygen
(`vendor/tinygen/`), runtime in C (`runtime/`). No Python or Crystal is required.

---

## 3. Lexical structure

- Source is UTF-8; identifiers are ASCII letters/digits/underscore, starting with a letter or
  underscore. Keywords are contextual identifiers.
- Comments start with `#` and run to end of line.
- Integer literals: decimal digits with optional `_` separators.
- Float literals: digits with `.` and fractional digits.
- Double-quoted string literals use `"..."`, escapes `\n`, `\t`, `\r`, `\"`, `\'`, `\\`,
  `\#`, interpolation `#{expression}`, and the field shorthand `#@field`. A string is a
  GC-managed `String`.
- Single-quoted string literals use `'...'` with Ruby-style semantics: no interpolation;
  only `\\` and `\'` are escaped, other backslashes are literal.
- Symbol literals use `:name` (for example `:ok`, `:see_other`) and have the builtin
  `Symbol` type. Symbols support `==`, `!=`, `.to_s`/`.to_string`, interpolation, `puts`,
  `case` value patterns, and `Hash(Symbol, V)` keys.
- Boolean literals: `true`, `false`. `nil` is not supported.
- Newline terminates a statement; `;` is equivalent to a newline. Multiple blank lines are
  ignored. Parentheses/argument lists may span lines.
- Operators: `+ - * / %`, `== != < <= > >=`, `&& || !`, unary `-`, `=`, `+= -= *= /= %=`,
  ternary `cond ? a : b`.
- `@name` is an instance field access; `self` is the receiver inside instance methods.
- Keywords: `module`, `def`, `self`, `include`, `extend`, `require`, `alias`, `if`, `elsif`,
  `unless`, `else`, `while`, `until`, `loop`, `for`, `in`, `begin`, `do`, `case`, `when`,
  `return`, `break`, `continue`, `next`, `redo`, `try`, `forall`, `where`, `includes`,
  `true`, `false`, `end`. Builtin names: `Ok`, `Err`, `Some`, `None`, `panic`.
- Statement modifiers: any statement may be followed by `if cond`, `unless cond`,
  `while cond`, or `until cond`.

There are no first-class lambdas/closures, hashes, arrays, indexing, `nil`, `print`, or C
casts in v0. Synchronous `do ... end` blocks with `yield`, block parameters, return values,
and outer-local capture are supported for functions and module methods; `.times`/`.upto`/
`.downto`/`.step ... do |i|` remain integer iterator statement forms. There are no `.each`,
`{}` blocks, stored `Proc` values, or Range values outside `for`.

---

## 4. Types

Static types are checked before code generation. Current builtin types:

| Type name | Kind / representation | Notes |
|---|---|---|
| `Int`, `Int64` | unboxed signed 64-bit | canonical type `Int64` |
| `Int32` | unboxed signed 32-bit | literal adaptation supported |
| `Float`, `Float64` | unboxed IEEE double | canonical `Float64` |
| `Bool` | unboxed 8-bit boolean | `true`/`false` |
| `String` | GC pointer to immutable UTF-8 string object | `+`, `==`, `!=`, interpolation |
| `Symbol` | GC pointer to immutable static symbol name | `:name` literals, `==`, `!=`, interpolation, `.to_s` |
| `Void` (also `Unit`) | no value | function with omitted return type |
| `Result(T, E)` | GC box `{tag, payload}` (`Ok`/`Err`) | error handling; generic builtin |
| `Option(T)` | GC box `{tag, payload}` (`Some`/`None`) | optional values; generic builtin |
| `Array(T)` | GC pointer to growable array | `[...]`, `Array(T).new(length, value)`, indexing, push/pop/clear/each |
| `Slice(T)` | GC pointer to array view | `array[start..end]`, indexing/assignment |
| `Hash(K, V)` | GC pointer to insertion-ordered map | `{k => v}`, `has?`, `delete`, `each` |
| `Proc(Arg..., Ret)` | GC pointer to closure `{fn, env}` | `proc do \|args\| ... end`, `.call` |
| Module name (and `Box(T)`) | GC reference to a module instance | `module Point`, generic modules |
| Union alias | tagged GC box | `alias Shape = Circle \| Rect` |

Rules:

- Function/method parameters and fields require explicit type annotations.
- Non-void function/method returns require `: Type`; omitted return type means `Void`.
  `initialize` must have no return annotation and is `Void`.
- Local variables are inferred from their first assignment, or declared explicitly:
  `x = 1` (Int64), `x : Int32 = 1`.
- No implicit numeric conversion between variables of different widths. Integer literals and
  float literals adapt to the expected type in assignments, arguments, returns, and binary
  expressions (`x : Int32 = 5; x + 7`).
- Binary arithmetic/comparison operands must have the same type after literal adaptation.
  `/` on integers truncates toward zero; `%` is integer-only. Signed arithmetic only in v0.
- A module value can be converted implicitly to a union alias that contains that module.
  The reverse requires `case` narrowing.

---

## 5. Top-level declarations

A program consists of source files loaded via compile-time `require`.

```stone
require "./lib/greeter"     # path relative to this file; ".stone" may be omitted

module Point
  ...
end

alias Shape = Circle | Rect

def main : Int
  0
end
```

- `require` is compile-time and idempotent: each resolved file is parsed once and its
  declarations added to the program. There is no runtime require/load.
- A relative require may point to a directory (`require "./models"`); the compiler
  recursively loads every `.stone` file beneath it in sorted path order. This enables a
  Rails-style single application manifest (for example `src/application.stone` requiring
  `./core`, `./public`, `./admin`) so individual source files do not need their own
  `require` directives.
- Relative requires (`require "./lib/greeter"`) resolve from the requiring file. A bare
  `require "name"` first tries a file relative to the requiring source, then resolves an
  installed chip: `chips/<name>/src/<name>.stone` (with fallbacks `src/lib.stone`,
  `<name>.stone`, `lib.stone`, `main.stone`); `require "name/sub"` resolves
  `chips/name/src/sub.stone` (or `chips/name/src/name/sub.stone`).
- Chips are fetched into `<project>/chips/` by `chips install`; see §5.3.
- Duplicate module or alias names are compile errors. Top-level functions may be
  overloaded; duplicate overload signatures are compile errors.
- **Top-level statements are allowed** alongside declarations, like Crystal/Ruby:
  ```stone
  puts "Hello, world!"
  ```
  If a program has any top-level executable statements, they form an implicit script entry
  point: required files' top-level statements execute first (in load order), then the
  requiring file's top-level statements; the process exits 0. No `main` function and no
  `return 0` are needed.
- If there are **no** top-level statements, an explicit `def main : Int` with no parameters
  is used as the entry point; its `Int` return value becomes the process exit status. If
  both top-level statements and `def main` exist, the top-level statements are the entry
  point and `def main` is an ordinary function.
- Top-level functions and declarations may appear in any order across loaded files.
  Generic function bodies are checked/compiled at each monomorphized call site.
- All concrete top-level functions, type methods, and methods of modules with fields are
  compiled (so errors in uncalled reachable definitions are reported). Methods of stateless
  mixin modules are validated only when mixed into a concrete receiver.

### 5.1 Functions

```stone
def add(a : Int, b : Int) : Int
  a + b
end
```

- Parameter list parentheses may be omitted only when there are no parameters:
  `def main : Int` and `def value : Int` are valid.
- Calls use parentheses for arguments (`add(2, 3)`). Zero-argument calls omit parentheses
  when the identifier is not a local variable (`foo` calls `def foo` if it has no required
  params; a local shadows it). Zero-argument module methods, `Proc#call`, and zero-argument
  `Std::*` intrinsics also accept the parentheses-free form; the linter enforces omitting
  empty `()`.
- Parentheses may be omitted for function calls with arguments when they appear on the same
  line and start with a literal, `@field`, or non-keyword identifier:
  `greet "Bob", 2`. Evaluation and type checking are identical to `greet("Bob", 2)`.
- `puts expr` and `puts(expr)` are builtin call forms.

### 5.1.1 Function and method overloading

Functions, instance methods, type methods, constructors (`initialize`) and trait
methods may be overloaded by parameter types and arity:

```stone
def show(x : Int) : String
  "int:#{x}"
end

def show(x : String) : String
  "str:" + x
end

module Box
  def put(x : Int) : String
    "int"
  end

  def put(x : String) : String
    "str"
  end
end
```

- Overloads are selected statically at the call site. Signatures match on parameter
  count, parameter types, keyword names and generic arity; return types are not part
  of the signature and cannot distinguish overloads.
- Positional parameter names may differ between overloads; duplicate signatures are
  compile errors. A defaulted parameter does not create a distinct signature from the
  same required parameter type.
- Selection prefers exact type matches, then integer literals fitting an integer
  parameter, then module-to-trait/union conversions. A unique arity/type match is
  required; ambiguous calls and calls with no matching overload are compile errors.
- Mixin inclusion and `extend` merge overloads by signature: a module's own method
  overrides a mixin method with the same signature, while distinct overloads coexist.
  Two different mixins providing the same signature conflict.
- Trait implementations and runtime trait dispatch match the overload corresponding to
  the selected argument types.
- Overload resolution does not use expected return type; expressions whose type cannot
  be inferred (for example bare `None`) must match a single overload or be rejected as
  ambiguous.
- Methods called with block syntax (`obj.method { ... }`) are currently selected by
  declaration order rather than overload resolution.

### 5.2 Generic functions

```stone
def identity(x : T) : T forall T
  x
end

def describe_one(x : T) : String forall T where T includes Named
  x.label
end
```

- `forall T, U` introduces type variables usable in parameter and return annotations.
- Type arguments are inferred from argument types; there is no explicit type-argument
  syntax. Every `forall` variable must be inferable from the call's arguments.
- Generic functions are monomorphized per concrete type substitution (mangled native
  procedure per type combination).
- `where T includes M` constrains `T` to a module type whose transitive `include` closure
  contains module `M`. Violations are compile errors at the call site.
- Generic functions are top-level only in v0; generic methods, generic modules, and explicit
  `where` on non-module type variables are not implemented.

---

### 5.3 Chips and package requires

stone's package manager is `chips` (built as `build/chips` by `make`), modeled after
Crystal's shards. A project has a `chips.yml`, a generated `chips.lock`, and dependencies
installed into `chips/<name>/`.

```yaml
# chips.yml
name: myapp
version: 0.1.0
dependencies:
  greeter:
    github: someuser/greeter
    version: 0.1.0
  localhelper:
    git: ../helper-repo
    branch: main
```

```sh
make
./build/chips install      # fetch dependencies into chips/ and write chips.lock
./build/chips update       # ignore locked commits and re-resolve all dependencies
./build/chips list         # show locked chips, commits and sources
./build/chips init         # create a chips.yml skeleton
./build/chips version

# app source:
require "greeter"          # loads chips/greeter/src/greeter.stone
puts Greeter.message
```

- Supported dependency sources: `github: owner/repo` (cloned from
  `https://github.com/owner/repo.git`, or a full URL if given), and `git: <url-or-path>`
  (useful for local repositories/tests). One exact ref selector: `version:` (tag; falls back
  to `v<version>`), `branch:`, `commit:`/`ref:`. Default is the repository's default branch.
- `chips install` reads `chips.yml`, recursively reads each installed chip's `chips.yml` for
  transitive dependencies, clones into temporary directories, checks out the selected ref,
  records resolved commit SHAs in `chips.lock`, and moves repositories to `chips/<name>`.
  Existing locked commits are reused on a repeat install; `chips update` ignores them.
- A chip repository provides its stone entry at `src/<chip-name>.stone` (alternate fallback
  paths are listed above), and may `require` other chips by name. Relative requires inside a
  chip resolve relative to the chip file, then fallback to chip resolution.
- Duplicate dependency names from different sources are an error; cycles are broken by the
  visited set. Missing locks are created; `chips/` is typically git-ignored while
  `chips.lock` is committed for apps.

---

### 5.4 Standard library (`std`)

stone ships a deliberately small standard library in the compiler repository's `std/`
directory. It is organized by nested module domain:

- `std/core/` — `Std::Core::Math`, `Std::Core::String`, `Std::Core::Assert`
  (the top-level `Std::Math`/`Std::String`/`Std::Assert` names remain available as
  compatibility wrappers via `std/math.stone`, etc.)
- `std/data/` — `Std::Json`, `Std::Sqlite`, `Std::Redis`
- `std/system/` — `Std::App`, `Std::Auth`, `Std::Buf`, `Std::Cache`, `Std::Crypto`,
  `Std::Env`, `Std::Ets`, `Std::Fs`, `Std::Html`, `Std::Image`, `Std::Node`, `Std::Process`, `Std::Session`,
  `Std::Supervisor`, `Std::Time`, `Std::Url`
- `std/http/` — `Std::Http::Headers`, `Std::Http::Cookie`, `Std::Http::CookieOptions`,
  `Std::Http::CookieJar`, `Std::Http::Status`, `Std::Http::Mime`,
  `Std::Http::Upload`, `Std::Http::Form`, `Std::Http::Multipart`,
  `Std::Http::Request`, `Std::Http::Response`, `Std::Http::Context`,
  `Std::Http::Server` (split into one file per nested module; `std/http.stone` is the manifest)
- `std/web/` — `Std::Web::*` MVC/router/middleware modules (`std/web.stone` manifest)

A directory require loads every `.stone` file below it in sorted order, so
`require "std/core"` loads all core modules at once. Existing module-focused paths keep
working through thin wrapper files:

```stone
require "std"                  # umbrella: math, string, assert, json, sqlite, redis, http, web
require "std/core"             # canonical nested core modules
require "std/math"             # compatibility wrapper for Std::Math
require "std/json"             # data module wrapper
require "std/core/math"        # direct canonical module path

puts Std::Core::Math.abs(-5)   # 5
Std::Core::Assert.eq_int(4, 4, "math")
puts Std::Core::String.repeat("ab", 3)   # ababab
puts Std::Math.abs(-5)         # compatibility wrapper also works
```

Available modules:

| Module | Functions / API |
|---|---|
| `Std::Math` | `abs`, `min`, `max`, `clamp`, `sign`, `is_even`, `is_odd`, `gcd`, `lcm`, `pow`, `abs_float`, `min_float`, `max_float` |
| `Std::String` | `concat`, `equals`, `repeat` |
| `Std::Assert` | `assert`, `fail`, `eq_int`, `eq_int32`, `eq_float`, `eq_bool`, `eq_string` |
| `Std::Json` | `parse`, `stringify`, `kind`, `is_*`, `as_*`, `array_len`, `array_get`, `object_len`, `object_key`, `object_value`, `get`, `get_str`, `get_int`, `get_bool`, `get_obj`, `get_arr`, `has`, `null`, `from_bool`, `from_int`, `from_float`, `from_string`, `array_new`, `array_push`, `object_new`, `object_set`, `escape`, `merge` |
| `Std::Sqlite` | `open`, `close`, `exec`, `query`, `rows`, `cols`, `get`, `get_int`, `is_null`, `free_result` |
| `Std::Redis` | `connect`, `close`, `cmd`, `get`, `set`, `del` |
| `Std::Process` | `spawn`, `spawn_named`, `spawn_link`, `spawn_dirty`, `current`, `send`, `send_named`, `send_term`, `receive`, `try_receive`, `receive_timeout`, `receive_if`, `sleep`, `yield_now`, `alive?`, `failed?`, `monitor`, `demonitor`, `monitor_ref`, `demonitor_ref`, `info`, `link`, `unlink`, `trap_exit`, `exit`, `exit_current` |
| `Std::Supervisor` | `start_link`/`start`/`start_link_children`/`start_children`/`start_link_specs`/`start_specs`, `Child.new(factory, restart, shutdown_ms)`, `stop(pid)` |
| `Std::Node` | `start(name, host, port) -> Result(Int,String)`, `connect(name, host, port) -> Result(Int,String)`, `send(node, process, message)`, `send_term(node, process, term)`, `disconnect(node)`, `local_name`, `stop` |
| `Std::Http` | `Std::Http::Server.new` (handler block), `server.bind_tcp(port)` returning address, `server.listen`, `server.run(max_requests)`; context has `request` (`method`, `path`, `query`, `body`, `content_type`, `cookies`, `referer`, `user_agent`, `remote_addr`, `raw_headers`, `headers`, `header`, `header_values`, `has_header?`, `cookie`, `cookie_jar`) and `response` (`status`, `content_type`, `body`, `headers`, `print`, `header`, `set_header`, `add_header`, `remove_header`, `headers_obj`); `Headers` (`parse`, `get`, `all`, `has?`, `set`, `add`, `remove`, `clear`, `length`, `to_s`), `Cookie` (`parse`, `build`, `expire`, `encode_value`, `decode_value`), `CookieOptions` (`render`), `CookieJar` (`get`, `set`, `delete`, `has?`, `names`), `Status` classes/reasons, `Mime.for_path` |
| `Std::Web` | Kemal-style application framework: `Application.new`, `get/post/put/patch/delete/options/any`, `scope(prefix)`, `before`/`after`/`before_routing`, `use(middleware)`, `static(root)`, `not_found`, `error`, `run(port)`; automatic `_method` overrides via `MethodOverride`; `Context` params/query/form/cookies/attributes + `path_under?`/`mutating?` + `text/html/json/redirect/set_cookie/halt`; `Router`, `Route`, `Middleware` trait, `Pipeline` |

Built-in `String` methods are available on any string value:
`length`/`size`, `byte_at(i)`, `substring(start, len)`, `contains(s)`, `starts_with(s)`,
`ends_with(s)`, `index_of(s)` (returns `-1` when absent).

Behavior notes:

- Integer math functions operate on `Int` (`Int64`); float helpers take `Float`.
- `gcd`/`lcm` use absolute values and return `0` when both inputs are zero (`lcm` with
  either input zero returns `0`).
- `pow(base, exp)` requires a non-negative exponent; a negative exponent panics.
- `clamp(n, lo, hi)` assumes `lo <= hi`; values below `lo` return `lo`, above `hi` return `hi`.
- `Std::String.repeat(s, count)` returns `""` for `count <= 0`.
- `Std::Assert.eq_*` panics with `message: expected <expected>, got <actual>` on mismatch.

### JSON

`Std::Json` is a strict JSON parser/serializer backed by `runtime/std_runtime.c`. JSON values
are opaque GC-managed `Int` handles; errors are returned as `Result(Int, String)`:

```stone
require "std/json"
r = Std::Json.parse("{\"name\":\"stone\",\"nums\":[1,2,3]}")
if r.err?
  panic(r.error)
end
v = r.value
puts Std::Json.as_string(Std::Json.get(v, "name").value)
nums = Std::Json.get(v, "nums").value
puts Std::Json.as_int(Std::Json.array_get(nums, 1))     # 2
puts Std::Json.stringify(v)
```

`Std::Json.get` returns `Option(Int)`. `as_*` accessors panic on a kind mismatch; check with
`kind`/`is_*` first. Builders (`null`, `from_*`, `array_new`/`array_push`,
`object_new`/`object_set`) construct values without parsing text.

### SQLite and Redis

Both clients are runtime-backed handles (`Int`) with `Result` errors:

```stone
require "std/sqlite"
db = Std::Sqlite.open("app.sqlite").value
Std::Sqlite.exec(db, "CREATE TABLE IF NOT EXISTS t(id INTEGER PRIMARY KEY, name TEXT)")
Std::Sqlite.exec(db, "INSERT INTO t(name) VALUES ('tokyo')")
res = Std::Sqlite.query(db, "SELECT id, name FROM t").value
puts Std::Sqlite.get(res, 0, 1)        # tokyo
puts Std::Sqlite.get_int(res, 0, 0)    # 1
Std::Sqlite.free_result(res)
Std::Sqlite.close(db)
```

`exec` returns affected rows; `query` materializes rows/columns; `is_null` distinguishes SQL
NULLs. `Std::Redis` speaks RESP2 over a TCP socket (`connect(host, port)` returns a connection
handle): `cmd(conn, "PING")`, `set`, `get` (nil becomes `""`), `del`, `close`. RESP arrays are
not supported by `cmd` yet. Linking a stone binary requires `-lsqlite3` and `-pthread` (the
normal `stonec` commands handle this).

### HTTP server (Crystal-style handler)

`Std::Http` is a nonblocking epoll HTTP/1.1 server with keep-alive, a worker-thread pool
(default worker count = CPU count capped at 8; override with `STONE_HTTP_WORKERS`), compiled
context handlers, and a Crystal-like API:

```stone
require "std/http"

server = Std::Http::Server.new do |context|
  context.response.content_type = "text/plain"
  context.response.print "Hello world, got #{context.request.path}!"
end

address = server.bind_tcp(8080)
puts "Listening on http://#{address}"
server.listen
```

- `Std::Http::Server.new do |context| ... end` installs the single request handler.
 - `server.bind_tcp(port)` binds `127.0.0.1` and returns an address string such as
   `"127.0.0.1:8080"`; `server.listen` blocks serving until terminated; `server.run(max_requests)`
   stops after N completed requests (useful for tests).
- `context.start_stream(handler, content_type, headers)` sends a chunked response and
  runs `handler` in an isolated lightweight process; `handler` receives a native stream
  handle used through `Std::Http::Stream#write`/`#close`. `context.start_websocket(handler)`
  performs the RFC 6455 upgrade and exposes `Std::Http::Stream#ws_receive`,
  `#ws_send_text`, `#ws_send_binary`, and `#ws_close`.
- `server.enable_http2(true)` accepts cleartext HTTP/2 (`h2c` prior knowledge) via
  libnghttp2 on the same listener while preserving HTTP/1.1 keep-alive handling.
- `context.request` fields: `method`, `path`, `query`, `body` (raw POST body, up to 64 MB),
  `locale` (from the `locale` cookie, normalized to `ru`/`kg`/`en`), `cookies` (raw `Cookie`
  header), and `content_type`. `context.response` fields: `status` (default 200),
  `content_type` (default `text/plain`), `body`, `headers` (raw extra response headers such
  as `Location:` / `Set-Cookie:` lines), plus `print(text)` which appends to `body`.
- `Std::Http.serve_static(context, root, path)` serves files below `root` for `/css/`,
  `/js/`, `/assets/`, `/uploads/`, `/favicon.ico`, `/robots.txt`, and `/mix-manifest.json`;
  it returns `true` after writing a 200 or 404 response, or `false` when the route is dynamic.
- Routing is ordinary handler code: inspect `context.request.path`/`method` and set the
  response. There is no separate route table in the DSL.
- Handler blocks are compiled to C callbacks; they cannot capture local variables from the
  enclosing scope yet and may reference top-level functions/modules. Use
  `Std::App.configure(db, root)` / `Std::App.db()` / `Std::App.root()` to pass shared
  configuration into handlers without closures.

### Processes and concurrency (`std/process`)

stone processes are BEAM-inspired lightweight processes with isolated stacks and mailboxes,
scheduled onto a pool of pthread scheduler workers. The runtime has a timer
thread for `sleep`/receive timeouts, copied string messages, and copied structured terms
(`Std::Term`). Preemptive reduction ticks (`stone_process_tick` at function entries and loop
backedges) and process stack-limit guards are opt-in via the separate `Std::Beam` module:
`require "std/beam"` enables them for the program, while programs that only require
`std/process` or `std` omit the ticks and pay zero per-call overhead. Spec builds opt in via
`std/beam` when they exercise preemption. API design compares with
the common models:

| Model | Spawn | Send | Receive / wait |
|---|---|---|---|
| Erlang/BEAM | `spawn(fun() -> ... end)` | `Pid ! Msg` | `receive Pattern -> ... after ... end` |
| Elixir | `spawn(fn -> ... end)` | `send(pid, msg)` | `receive do ... after ... end` |
| Crystal | `spawn do ... end` (fiber) | `Channel#send` | `Channel#receive`, `select` |
| Go | `go f()` (goroutine) | `ch <- v` | `<-ch`, `select` |
| stone | `Std::Process.spawn do ... end` | `Std::Process.send(pid, msg)` | `Std::Process.receive` / `receive_timeout` / `receive_if` |

stone deliberately adds no keywords or operators for concurrency: `!` is unary boolean
negation, `yield` is the existing block keyword, and `receive`/`send` are ordinary method
names. Spawn uses the existing trailing `do ... end` block → `Proc(Void)` conversion.
`case` dispatches on received values, and a predicate-based `receive_if` gives selective
receive without introducing pattern-matching syntax. Pids are opaque `Int` handles, matching
other standard-library runtime handles.

```stone
require "std/process"

main = Std::Process.current

worker = Std::Process.spawn do
  msg = Std::Process.receive
  Std::Process.send(main, "echo:" + msg)
end

Std::Process.send(worker, "hello")
reply = Std::Process.receive_timeout(1000)
if reply.some?
  puts reply.value        # echo:hello
end
```

- `Std::Process.spawn(f : Proc(Void)) : Int` and `spawn_named(name, f)` return a pid.
- `spawn_dirty(f)` and `spawn_dirty_named(name, f)` place the process on a dedicated dirty
  scheduler pool (`STONE_DIRTY_SCHEDULERS`, default 4, capped at 32) so blocking C/FFI work
  does not occupy a normal scheduler worker. Dirty processes support the same links,
  monitors, mailboxes, timers, and failure containment as normal processes.
- `send(pid, message : String) : Bool` copies the string into the target mailbox; a message
  to a dead or unknown pid returns `false`.
- `receive : String` parks the process; `receive_timeout(ms) : Option(String)` and
  `try_receive : Option(String)` avoid blocking indefinitely. `receive_if(Proc(String, Bool))`
  scans the mailbox for the first matching message; `receive_if_timeout(predicate, ms)`
  does the same with a timeout and leaves non-matching messages in the mailbox.
- `whereis(name : String) : Option(Int)` resolves a registered process name.
- `Std::Term` provides BEAM-style structured terms as Ruby-style value modules under
  `Std::Term`: `Atom.new(value)`, `String.new(value)`, `Binary.new(value)`,
  `Integer.new(value)`, `Float.new(value)`, `Pid.new(value)`, `Tuple.new`,
  `List.new`, and `Map.new`. They implement the `Std::Term::Base` trait (`handle : Int`).
  Containers use `add` (`Tuple`/`List`) and `put`/`get`/`key`/`value` (`Map`), with both
  instance methods and class-level forms such as `Std::Term::Tuple.add(tuple, item)` and
  `Std::Term::Map.put(map, key, value)`; `length`/`get` are available on containers.
  Kind predicates live on `Std::Term`: `atom?`, `string?`, `binary?`, `integer?`,
  `float?`, `pid?`, `tuple?`, `list?`, `map?`, plus `equal?`. `Std::Term.wrap(handle)`
  converts a raw runtime handle to its concrete term module; `case term when
  Std::Term::Tuple ... end` narrows the branch variable.
  `Std::Process.send_term(pid, term)` and `send_named_term(name, term)` deep-copy the term
  tree into the target mailbox; `receive_term`, `try_receive_term`,
  `receive_term_timeout`, `receive_term_if`, and `receive_term_if_timeout` receive terms
  selectively. String and term messages share one ordered mailbox and non-selected message
  kinds remain queued.
- `sleep(ms)` parks the process (not the scheduler worker); `yield_now` requeues it;
  `alive?(pid)` reports process state; `failed?(pid)` reports an unhandled panic/exception;
  `current` returns the current pid; `count` returns the number of live processes.
- `put(key, value) : Option(String)`, `get(key) : Option(String)`,
  `erase(key) : Option(String)`, and `erase_all` manage a process-private string
  dictionary. Values are copied on write and isolated between processes.
- `Std::Ets` provides BEAM-style in-memory term tables: `Std::Ets.create(:name, :set | :bag | :duplicate_bag)`
  and `Std::Ets::Table.new(:name, kind)` return a named table (reusing an existing
  table of that name); `Std::Ets.table(:name) : Option(Table)` looks it up;
  `Std::Ets.delete(:name)` removes it. Tables store deep-cloned `Std::Term::Base`
  tuples whose first element is the key: `insert`, `get`, `lookup`, `member?`,
  `count`, `empty?`, `delete_key`, `delete`, `delete_all`, `clear`, `all`, `name`,
  `kind`, `id`, `destroy`. `:set` replaces a tuple per key, `:bag` keeps distinct
  tuples per key, `:duplicate_bag` allows duplicates. Tables are mutex-protected,
  usable across processes, and owned by their creating process (deleted when that
  process terminates).
- `send_after(ms, pid, message) : Int` schedules a timer message and returns a timer id
  (0 if the target is dead); `cancel_timer(id) : Bool` cancels a pending timer. Timers
  are serviced by the runtime timer thread and do not block a scheduler worker.
- Worker process failures are contained: an unhandled panic/exception marks that process
  dead and the scheduler/runtime continues. Exceptions caught by `try/rescue` follow the
  process across scheduler thread switches. `monitor(pid)` delivers
  `DOWN:<pid>:<reason>` on normal exit (`normal`) or failure (the panic/exception message)
  and `DOWN:<pid>:noproc` when the target is already gone; `demonitor(pid)` removes it.
  `monitor_ref(pid)` returns a reference and delivers a structured `DOWN` map term
  (`event`, `ref`, `pid`, `reason`); `demonitor_ref(ref)` cancels it.
  `info(pid)` returns a map term with `pid`, `state`, `alive`, `failed`, `trap_exit`,
  `dirty`, `mailbox`, `reductions`, and `name`.
- `spawn_link(f)` and `link(pid)` create bidirectional links. An abnormal exit propagates
  to linked processes that are not trapping exits; with `trap_exit(true)` a linked exit is
  delivered as `EXIT:<pid>:<reason>` instead. `unlink(pid)` removes the link.
  `exit(pid, reason)` sends an exit signal (`kill` cannot be trapped and becomes `killed`),
  and `exit_current(reason)` terminates the calling process with `normal` or abnormal status.
- `Std::Supervisor.start_link(child, max_restarts = 5, max_seconds = 60)` / `start(...)`
  run a single permanent supervised child and restart it after exit; restarts are limited
  to `max_restarts` per `max_seconds` window, and exceeding the budget fails the supervisor
  with `restart_limit`. `Std::Supervisor.start_link_children(children, strategy = "one_for_one",
  max_restarts = 5, max_seconds = 60)` / `start_children(...)` supervise multiple permanent
  children using `one_for_one`, `one_for_all`, or `rest_for_one` restart strategies.
  For per-child policies, `Std::Supervisor::Child.new(factory, "permanent" | "transient" | "temporary", shutdown_ms = 5000)`
  specs are accepted by `start_link_specs` / `start_specs` (same options): `permanent`
  restarts on any exit, `transient` only on abnormal exits, and `temporary` never restarts.
  Supervisors monitor children, send `shutdown` and wait up to `shutdown_ms` before
  `kill`. Nested supervisors are plain child factories running `Std::Supervisor.run*`,
  with shutdown cascading through the tree. `Std::Supervisor.stop(pid)` stops children
  gracefully and exits the supervisor normally.
  Dynamic supervisors: `start_dynamic(max_restarts = 5, max_seconds = 60)` plus
  `start_child(sup, name, factory, restart = "permanent", shutdown = 5000)`,
  `terminate_child(sup, name)`, `stop_dynamic(sup)`. Factories are registered by name
  and restarted one-for-one using structured monitor `DOWN` events.
- `Std::Node` starts a TCP node listener (`start` returns the bound port; port `0` picks
  a free port), connects to remote nodes by name (`connect`), and sends copied string
  or serialized `Std::Term::Base` messages to a registered process name on a remote
  node (`send`, `send_term`). Messages are length-prefixed over TCP and decoded into
  local mailboxes; `disconnect` closes a remote link and `stop` closes the listener and
  all links. Node listeners and outgoing sends run on dedicated threads/blocking
  workers, not scheduler workers.
- `STONE_PROCESS_SCHEDULERS` overrides the scheduler worker count (default CPU count, capped
  at 32/64); `STONE_PROCESS_STACK_MAX_KB` sets the per-process stack limit (default
  64 KiB, 1–16384 KiB); `STONE_PROCESS_STACK_KB` is a fallback limit when
  `STONE_PROCESS_STACK_MAX_KB` is unset. Process stacks are carved from shared
  power-of-two-slot mmap arenas (one VMA per arena, pages committed on touch, returned
  with `MADV_DONTNEED` on exit); with `std/beam`, runtime ticks enforce the stack limit
  and fail only the offending process with `stack_overflow` instead of crashing the runtime. Parked
  processes copy their live stack bytes into a GC-rooted buffer and release stack pages
  with `MADV_DONTNEED`, restoring the same virtual stack on resume; idle processes
  therefore need only a few hundred bytes of physical memory instead of a stack page.
  `Std::Process.info` reports `stack_bytes` (peak used) and `stack_reserved_bytes` (slot
  size); `STONE_PROCESS_MAX` caps live processes (default 100000); `STONE_DIRTY_SCHEDULERS`
  sizes the lazy dirty scheduler pool (default 4); `STONE_BLOCKING_WORKERS` sizes the
  lazy C-work offload pool (default 4). Blocking filesystem calls (`Std::Fs.read`,
  `write`, `copy`, `list`, `run`, `capture`, `remove`), SQLite calls (`open`,
  `exec`, `query`), bcrypt hash/verify, and Redis connect/command calls called from
  lightweight processes run on blocking workers while the calling process parks, so
  normal scheduler workers stay responsive.

HTTP/1 and cleartext HTTP/2 request handlers run asynchronously in isolated lightweight
processes: a parked handler (sleep, blocking offload, message wait) does not block the
HTTP epoll worker or other connections, and responses are delivered back to the owning
worker through an eventfd completion queue. HTTP/2 streams are multiplexed per
connection and responses are submitted on the owning worker when each handler process
finishes; connection teardown is deferred while streams are pending. Stream/WebSocket
callbacks also run in isolated lightweight processes and socket waits park the process.
A stone-level `panic` or uncaught exception returns 500 or closes that connection without
terminating the server. SSE and WebSocket callbacks run directly as lightweight processes
(no per-connection pthread); a runtime cleanup callback closes the socket if the handler
exits or panics. Implementation limits: structured `Std::Term` values cover atoms,
strings, binaries, integers, floats, pids, tuples, lists, and maps, but not functions or
references; Boehm GC and stone objects are shared rather than per-process isolated, so native
crashes/segfaults and capabilities that escape the process heap are not containable;
per-process heaps and broader automatic classification of arbitrary C calls are
not yet implemented (known blocking filesystem/SQLite calls are offloaded
automatically; arbitrary blocking work can opt in via `spawn_dirty`)
(links, trap_exit, monitors, process dictionaries, timers, and nested multi-child
supervisors with per-child restart/shutdown policies provide the primitives).
Process stacks use compact custom context switching (no `ucontext_t` per process) and
page-backed slot arenas, avoiding per-process VMAs and syscalls; pages are committed
lazily and released on process exit. A stackful C stack still costs at least one OS page
per live process; BEAM-scale millions at BEAM-level density would require stackless or
segmented stacks and per-process heaps. Stream/WebSocket socket waits park
the handler process through a central I/O poller (`stone_process_await_fd`) instead of
holding a scheduler worker inside `poll()`; the HTTP request listener still uses a pthread
epoll worker pool, and other blocking calls can use `spawn_dirty`.

### Web framework (`std/web`)

`Std::Web` is a small Kemal/router.cr-style framework layered on `Std::Http`:

```stone
require "std/web"

module Auth
  include Std::Web::Middleware
  def call(ctx : Std::Web::Context, nxt : Proc(Void))
    if ctx.cookie("sid") == ""
      ctx.redirect("/sign_in")
      return
    end
    nxt.call()
  end
end

app = Std::Web::Application.new
app.static("public")
app.use(LoggerMiddleware.new())

app.get("/users/:id") do |ctx|
  ctx.json_string("{\"id\":\"" + ctx.path_param("id") + "\"}")
end

admin = app.scope("/admin")
admin.use(Auth.new())
admin.get("/") do |ctx|
  ctx.html("dashboard")
end

app.not_found do |ctx|
  ctx.response.status = 404
  ctx.html("Not Found")
end

app.run(3004)
```

- `Std::Web::Router` stores `Route` objects with methods, patterns (`:param`, `*wildcard`),
  handlers (`Proc(Std::Web::Context, Void)`) and route-scoped middleware. Matching chooses the
  most specific path (static > param > wildcard), prefers exact methods over `any`, matches
  `HEAD` on `get` routes, and returns 405 with `Allow` when a path exists for another method.
- `scope(prefix)` returns a router sharing the route table with an added prefix and a snapshot
  of its middleware stack. `use(middleware)`, `before(handler)` and `after(handler)` compose a
  `Std::Web::Middleware` pipeline; middleware may call `nxt.call()` or short-circuit.
- `Application` owns the root router, global middleware, `before_routing` hooks (run before
  matching for auth/locale), `static(root)`, custom `not_found`/`error`
  handlers, and `run(port)`. `Context` provides `path_param`/`query_param`/`form_param`/`param`,
  `cookie`/`has_cookie?`/`cookie_jar`, `request_header`/`request_headers`/`request_header_values`,
  `get_header`/`set_header`/`add_header`/`remove_header`/`response_headers`,
  `attr`/`set_attr`, `set_effective_method`, `text`/`html`/`json_string`/`json_value`,
  `redirect`, `set_cookie`/`set_cookie_options`/`clear_cookie`, `header`, `halt`/`stop`, and
  route metadata.

  Paths are decoded and normalized (`Std::Web::Params.normalize_path`), so
  `ctx.path_under?("/admin")` works with trailing slashes; `ctx.mutating?` identifies
  non-GET/HEAD/OPTIONS requests. `Std::Web::MethodOverride.apply` runs automatically
  before dispatch and turns POST `_method=patch|put|delete` (url-encoded or multipart)
  into the effective route method. `Std::Http::Form` and `Std::Http::Multipart`
  provide generic form and upload parsing (`get`, `all`, `on?`, `int_value`, `value`,
  `has_value?`, `all_values`; `field`, `file`, `fields`, `values`, `Upload`).
- Application dispatch state reaches the HTTP handler through a runtime pointer
  (`Std::Web.set_application`/`Std::Web.application` internals) because
  `Std::Http::Server.new` blocks cannot capture locals. The route table is read-only after setup
  and safe across HTTP worker threads.

#### MVC bases

stone has no classes, so MVC building blocks are fieldless helper modules that operate
on fields declared by the concrete controller/view/model module:

```stone
module UsersController
  include Std::Web::Controller
  ctx : Std::Web::Context

  def initialize(@ctx : Std::Web::Context)
  end

  def show
    render_html("<h1>" + Std::Html.escape(param("id")) + "</h1>")
  end
end

module UsersModel
  include Std::Web::Model
  db : Int
  table : String

  def initialize(@db : Int)
    @table = "users"
  end
end

app.get("/users/:id") do |ctx|
  UsersController.new(ctx).show
end
```

- `Std::Web::Controller` provides `param`/`path_param`/`query_param`/`form_param`/`id`,
  request metadata (`body`, `content_type`, `locale`, `path`, `query`, `verb`,
  `effective_method`, `request_header`/`request_headers`/`request_header_values`,
  `cookie`/`has_cookie?`, `get_header`/`set_header`/`add_header`/`remove_header`),
  `render_html`/`render_text`/`render_json`/`render_body`, `redirect`,
  `set_cookie`/`set_cookie_options`/`clear_cookie`, `header`, `halt` and `stop`.
- `Std::Web::View` provides `h` (escaped text), `attr`, `bool_attr`, `buf_append`,
  `buf_text`, `buf_attr` and `context`.
- `Std::Web::Model` provides `query`, `execute`, `scalar`, `scalar_int`, `all`,
  `find_row`, `exists`, `count`, `insert_row`, `update_row`, `delete_row` and result
  accessors using `@db`/`@table`.

### Web/string helper intrinsics

- `Std::Buf` builds large HTML/strings efficiently: `new()`, `append(buf, s)`,
  `append_int(buf, n)`, `append_escaped(buf, s)`, `append_attr(buf, name, value)`,
  `to_string(buf)`. `append_escaped` and `append_attr` write directly into the buffer
  without intermediate strings.
- `Std::Html.escape(s)` escapes HTML text/attributes (`& < > " '`).
- `Std::Url.decode`, `Std::Url.encode`, and `Std::Url.query_get(query, key)` decode paths,
  form-encode query values, and read the first matching query parameter.
- `Std::Env.get(name)` / `Std::Env.get_int(name, fallback)` read environment variables.
- `Std::Json.merge(base, overlay)` recursively overlays JSON objects/arrays (used for widget
  translations); `Std::Sqlite.quote(s)` returns a safely quoted SQL string literal.
- Fast JSON getters (`get_str`, `get_int`, `get_bool`, `get_obj`, `get_arr`, `has`) avoid
  allocating `Option` boxes for hot paths.
- `Std::Cache` is an in-process TTL page cache: `get(key)`, `set(key, value)`,
  `clear()`. Keys/values are immutable GC strings; cached hits return the stored string
  directly. `Std::App.db()` opens one lazy `SQLITE_OPEN_NOMUTEX` connection per worker
  thread for the configured database path (falling back to the shared handle), avoiding
  SQLite mutex contention across HTTP workers.
- String methods: `strip`, `downcase` (ASCII + Cyrillic), and `to_i`.
- `Std::Auth.bcrypt_verify(password, hash)` verifies bcrypt hashes (`crypt_r`); requires
  linking `-lcrypt` (included by `stonec`).
- `Std::Session.create(user_id, ttl_seconds)` returns an opaque session token;
  `Std::Session.user_id(token)` resolves it (0 if missing/expired); `Std::Session.destroy(token)`
  revokes it. The store is in-process with a mutex.
- `Std::Fs.write(path, data)`, `Std::Fs.remove(path)`, and `Std::Fs.mkdirs(path)` return
  `Result(Int, String)`; `Std::Fs.read(path)` returns a file's contents (empty on error),
  `Std::Fs.run(cmd)`/`capture(cmd)` execute shell commands, `Std::Fs.exists(path)`/`copy(src, dst)`
  check/copy files, and `Std::Fs.remove` deletes them.
- `Std::Image.generate(source, output_dir, stem, ext, desktop_crop_json, mobile_crop_json)` runs
  the ImageMagick variant pipeline and returns JSON with `ok`, responsive `variants`, and `crops`.

Run the hello-world server and benchmark:

```sh
./build/stonec --release examples/hello_web.stone -o build/hello_web
./build/hello_web &                    # port 8080
oha -z 5s -c 16 --no-tui http://127.0.0.1:8080/
bash bench/hello_web.sh                # builds, verifies, prints JSON metrics
```

Resolution order for a `require` string is: relative to the requiring file, then the built-in
`std` tree (only for `require "std"` and `std/...`), then installed chips. The compiler finds
`std/` relative to the compiler executable's repository root (or `STONE_ROOT` if set), so it
works when compiling from any working directory. Numeric/utility modules are pure stone; JSON,
SQLite, Redis, and HTTP live in the C runtime (`runtime/std_runtime.c`) because stone v0 has no
arrays/maps/FFI yet. Other domain modules should be created by users or as chips, not added to
std by default.

---

## 6. Modules: types, objects, namespaces, mixins

There is no `class` or `struct`. `module` is the sole user declaration that can hold state
and behavior.

```stone
module Named
  def label : String
    "name=#{@name}"
  end
end

module Factory
  def self.origin : Point
    Point.new("origin", 0, 0)
  end
end

module Point
  include Named
  extend Factory

  name : String
  x : Int
  y : Int

  def initialize(@name : String, @x : Int, @y : Int)
  end

  def norm : Int
    @x * @x + @y * @y
  end
end
```

### Nested modules and namespaces

Modules can be nested or declared with a qualified path. The runtime/type name is the full
`::` path; nested names are namespaces for types, type methods, instance methods, and mixins.

```stone
module Outer
  module Mixin
    def label : String
      "outer-#{@name}"
    end
  end

  module Thing
    include Mixin          # resolves Outer::Mixin first, then outer scopes
    name : String
    def initialize(@name : String)
    end
    def self.kind : String
      "Thing"
    end
  end
end

module Outer::Other        # equivalent qualified declaration
  def self.message : String
    "other"
  end
end

t = Outer::Thing.new("x")
puts t.label
puts Outer::Thing.kind
puts Outer::Other.message
x : Outer::Thing = t
```

- Qualified access uses `::` for module/type paths (`Outer::Thing.new`,
  `Outer::Thing.kind`, `Result(Outer::Thing, String)`), while `.` remains value/member
  access (fields, instance methods, type method calls on a module path).
- Names inside a module are resolved lexically: `Outer::Mid::Thing` tries `Inner` as
  `Outer::Mid::Inner`, then `Outer::Inner`, then top-level `Inner`. Fully qualified
  `::` names and top-level names also resolve. Aliases remain top-level declarations (their
  names may be qualified, e.g. `alias Outer::Shape = ...`; nested alias declaration items
  are not yet parsed inside module bodies).
- Nested modules are flattened into the program as full module types; there are no runtime
  namespace objects/parent pointers. Nested `include`/`extend` resolve with the same lexical
  lookup, and duplicate full module names are errors.

### Fields and instances

- `field : Type` declares instance storage. Fields are zeroed when an object is allocated;
  set non-zero fields in `initialize`. Optional default initializers `field : Type = expr`
  are evaluated on every object allocation before `initialize` (so an `@param` in
  `initialize` can override them). Field slots are 8-byte aligned in v0.
- `Point.new(...)` allocates a GC object and calls `initialize` if present. Without
  `initialize`, `.new()` takes no arguments.
- In `initialize`, a parameter written `@x : T` automatically assigns field `x` as well as
  creating the parameter binding `x`.
- All module instances are GC-managed **reference** values: assignment copies the reference;
  identity/aliasing/cycles are possible; fields can hold module references.
- Fields are read with `obj.field` and written with `obj.field = value`; inside instance
  methods use `@field`.
- A module with no fields is still a valid empty instance if constructed with `.new()`, but
  it usually serves as a mixin/namespace.
- Modules are reopened by declaring `module Name` again (including in another required
  file); fields, methods, type methods, includes, and extends are merged. Duplicate fields
  and duplicate method overload signatures are errors; distinct overloads coexist.
- Modules may take type parameters: `module Box(T) ... end`. Instantiate with canonical type
  arguments in type positions and constructors: `b : Box(Int) = Box(Int).new(5)`, and call
  type methods as `Box(Int).make(...)` or `Box(Int)::make(...)`. Each distinct instantiation
  is a separate concrete module/struct; fields, methods, and local annotations substitute
  the type parameters.
- Parameterized generic modules can also contain generic methods; see section 7.
- Methods support visibility with `private`/`protected`/`public` before `def` or as a
  section line inside a module. Non-public methods may only be called from code whose
  lexical module is the defining module.
- Parameters may be optional (`b : Int = 5`), keyword-enabled by name, or keyword-only after
  a `*` marker (`def f(a : Int, *, b : Int = 5)`); named calls use `name: value`. Defaults
  may reference earlier parameters and `@fields`.

### Instance methods

- `def name(params) : Ret ... end` defines an instance method; receiver is `self`.
- Inside instance methods, `@field` accesses storage and `self` is the receiver value.
- Calling `obj.method(args)` is statically resolved to the receiver module's flattened
  method list. Unqualified zero-arg names inside an instance method may refer to a method
  of the same receiver if no local shadows it.
- Concrete receiver calls are statically resolved and pass the receiver pointer directly.
  Trait-typed values (`x : Named`) use boxed runtime type-id dispatch as described in §7.3.

### Type methods and `extend`

- `def self.name(params) : Ret ... end` defines a module-level (type) function, called as
  `Module.name(args)` (or `Module.name` when zero-arg).
- `extend M` inside module `T` copies `M`'s resolved type methods into `T`'s namespace at
  compile time. Conflicting extended type methods are errors.
- **Top-level `extend M`** imports `M`'s resolved type methods and stateless instance
  methods into the top-level script and top-level function scope, so they can be called
  without a receiver (type methods win if a module defines both with the same name;
  instance methods of modules with fields are not imported):
  ```stone
  module Dsl
    def self.greet(name : String) : Void
      puts "hi #{name}"
    end
  end
  extend Dsl
  greet "world"   # calls Dsl.greet("world")
  ```
  Extended methods are compile-time static dispatch; they do not leak into module instance
  methods or type methods (`self`/module scope resolves as usual). Unknown modules and
  ambiguous methods from two extended modules are compile errors.
- Type methods have no `self` or `@field` access; they may call `Module.new`, other type
  methods, and ordinary functions.

### Blocks and `yield`
- Any user function, instance method, type method, extended method, or block-taking
  `Module.new` initializer can be called with a trailing `do |params| ... end` block.
  Parentheses and parentheses-free call forms both work:
  ```stone
  def with_value(x : Int) : Int
    yield x * 2
  end

  r = with_value(3) do |v|
    puts v
    v + 1
  end
  ```
- `yield expr` / `yield(expr)` invokes the block synchronously. `yield` is an expression; its
  value is the block’s last expression/assignment result. Void blocks can just run
  statements. Block parameter types are inferred from the first `yield` argument types;
  later yields must agree. A block may declare fewer parameters than the yield passes;
  declaring more is a compile error.
- Blocks capture outer local variables by value into a GC env and copy mutations back after
  the call; multiple yields see each other’s mutations. Captured `self`/`@fields` work when
  the block is defined inside an instance method. Blocks compile inline into a specialized
  copy of the callee per call site.
- Block-taking calls (`foo(...) do ... end`) accept optional, positional, and named
  arguments, matching ordinary calls: `div class: "card" do ... end`. Parentheses-free
  member calls also accept comma-separated positional and named arguments.
- A `Proc(..., String)` argument accepts a block whose body is `Void`; the block evaluates
  to `""`. This lets route handlers write a response and implicitly return nothing while
  still using the same `Proc(Context, String)` route API as handlers that return a body.
- First-class closures: `proc do |x| ... end` produces a `Proc(Arg..., Ret)` value. Proc
  literals need an expected `Proc(...)` type (typed local, parameter, return, or collection
  callback context). Procs capture locals, `self`, and `@fields`; mutations to captured
  variables persist across calls on the same Proc object. Call them with `p.call(args)`.
  A trailing `do ... end` block passed to a parameter of type `Proc(...)` is automatically
  converted to a Proc value, so blocks can be stored or forwarded:
  ```stone
  def apply(x : Int, f : Proc(Int, Int)) : Int
    f.call(x)
  end

  puts apply(3) do |v|
    v * 2
  end
  ```
  `Array`/`Slice`/`Hash` support `.each do |value|` (and `Hash#each do |key, value|`).
- Current limits: `yield`/`return` inside a block, generic functions/methods with blocks,
  and escaping/async blocks are not supported. Function code using `yield` is only emitted
  when called with a block; calling it without one is a compile error.

### Mixins and `include`

- `include M` adds `M`'s instance methods to the including module at compile time. A module
  may include several mixins.
- Modules used as mixins must be **stateless** (no fields); including a module with fields
  is an error.
- Methods are flattened into the receiver; inside them `@field` resolves against the
  receiver's fields. Mixin validation checks every `@field` reference of an included method
  against every module that includes it (when the receiver has storage).
- An own method with a name takes precedence over an included method of the same name.
  Conflicting methods from two different mixins are compile errors.
- `include`/`extend` are compile-time only. There is no runtime inclusion, per-object
  `extend`, monkey-patching, open classes, or inheritance.

---

## 7. Polymorphism

stone has no implementation inheritance. Polymorphism has four forms: monomorphized
generics, static `includes` constraints, module traits with optional runtime interface
values, and closed tagged unions.

### 7.1 Parametric (generics)

Generic functions (`forall T`) are monomorphized. Each call with inferred concrete types
generates a specialized direct native function. There is no boxing of type parameters in v0
(all types are scalars/pointers at codegen level).

### 7.2 Structural protocols via mixin constraints

`where T includes M` is a compile-time protocol requirement. It is checked against the
concrete module type at each generic call, using the transitive `include` graph. Methods
called on `x : T` are resolved after substitution against the concrete receiver, giving
static structural-style behavior without virtual tables.

### 7.3 Module traits (`abstract def`) and trait values

A module declaring an `abstract def` is a **trait module**. `abstract def` writes only the
signature (no body and no `end` line):

```stone
module Named
  abstract def label : String

  def greet : String          # optional concrete default
    "hi #{label}"
  end
end

module Circle
  include Named

  def label : String
    "circle"
  end
end

module Rect
  include Named

  def label : String
    "rect"
  end
end
```

- `include Trait` is the implementation declaration. Every concrete module transitively
  including a trait must provide a public implementation for each abstract method whose
  parameter count/names/types, optional/keyword shape, and return type match the trait
  signature. Missing or mismatched methods are compile errors at the module definition.
- Concrete methods inside a trait are default implementations copied by `include`; when an
  implementing module defines its own method with that name, its signature must match.
- Trait modules must be fieldless, abstract trait methods must be public, and generic
  trait methods (`abstract def ... forall T`) are not supported. Generic trait modules are
  supported: `module Show(T); abstract def value : T; end`, implemented via
  `include Show(Int)`.
- A trait module cannot be instantiated (`Named.new` is an error).

Using a trait module as a type creates a **trait/interface value**:

```stone
def label_of(x : Named) : String
  x.label
end

circle : Named = Circle.new
rects : Array(Named) = [Circle.new, Rect.new]
```

- Concrete modules and trait values coerce implicitly when the concrete module includes
  the trait. Trait values can be stored in locals, fields, parameters, return types,
  arrays, slices, hashes, `Option`/`Result`, `Proc` parameters/results, and generic module
  instantiations such as `Box(Named)`.
- A trait value is represented as a GC `{data pointer, concrete type id}` box. Calling a
  trait method dispatches on the concrete module's type id across all concrete modules in
  the program that include the trait; static concrete calls and generic specializations
  remain direct calls.
- `x.is_a?(Circle)` tests the runtime concrete type; `x.is_a?(Named)` tests trait membership.
  `case x when Circle ... when Rect ... end` matches concrete modules or traits and narrows
  a single-pattern branch variable to that concrete module type. Exhaustive trait cases
  allow `case` expressions without `else`.
- Trait-to-supertrait conversion is implicit; converting between unrelated traits is
  allowed only when every concrete implementer of the source trait also implements the
  target trait.
- `where T includes M` constraints still monomorphize for concrete types; passing a
  trait-typed value specializes `T` to the trait value type, so calls such as `x.label`
  in the generic body use dynamic trait dispatch.
- Dynamic dispatch through trait values currently targets whole-program concrete modules;
  blocks/`yield` through trait-typed calls and generic trait methods are not supported.

### 7.4 Tagged unions and `case`

```stone
alias Shape = Circle | Rect

def area_of(s : Shape) : Float
  case s
  when Circle
    return s.area
  when Rect
    return s.area
  end
  return 0.0
end
```

- `alias U = A | B | ...` declares a union alias of two or more module types. Nested/primitive
  union members are not supported in v0.
- Assigning or passing a module value where a union alias is expected wraps it in a GC
  `{tag, object-pointer}` box (implicit conversion).
- `case subject` with a union subject uses `when Type` patterns (multiple comma-separated
  module names are allowed). Duplicate type patterns are errors. Inside a branch, if the
  subject expression is a local identifier and the `when` has one pattern, that name is
  narrowed to the branch's module type for the branch scope (so `s.area` resolves statically
  against `Circle` in the Circle branch); multi-pattern union branches do not narrow.
- General value `case`/`when` patterns (integers, floats, `Bool`, `String`, comma-separated
  alternatives, subjectless `case when cond`) are described in §8.
- `else` is optional for `case` statements. No exhaustiveness diagnostic is emitted for
  statements; an unmatched value falls through (no branch executes). The control-flow
  terminator recognizes a union `case` whose covered tags equal the alias member count (or
  any `case` with `else`) when all branches return.
- Tagged unions provide heterogeneous dynamic polymorphism (closed set of types) without
  inheritance or vtables.

Trait values provide open-world interface-style polymorphism without inheritance or
classes; tagged unions remain the closed set-of-types alternative.

---

## 8. Statements and control flow

### If / elsif / else, unless, ternary, modifiers

```stone
if x < 0
  return "negative"
elsif x == 0
  return "zero"
else
  return "positive"
end

unless ok
  puts "not ok"
else
  puts "ok"
end

label = x > 10 ? "big" : "small"
value = if x > 3
  "mid"
elsif x > 1
  "low"
else
  "tiny"
end
fallback = unless ready
  10
else
  20
end
```

- Conditions must have type `Bool`.
- `if/elsif/else`, `unless/else`, `if`/`unless` **expressions**, and `cond ? a : b` are all
  supported. `unless` cannot take `elsif`.
- `if`/`unless` expressions require an `else`; every branch must end with a value
  (expression, assignment, or nested expression-valued `if`/`case`). `x = if ... else ... end`
  and `cond ? a : b` infer a common result type from branches / coercion to expected type;
  branches may return/pass module values into an expected union.
- If every branch (including `else`) returns/terminates, the compiler marks the following
  path unreachable; otherwise a non-void function may need a final return or final value.
- Statement modifiers: `stmt if cond`, `stmt unless cond`, `stmt while cond`,
  `stmt until cond`. They may be chained; `while`/`until` modifiers are pre-test loops.

### Loops

```stone
while i <= n do
  total += i
  i += 1
end

until i >= 3
  puts i
  i += 1
end

loop do
  count += 1
  if count == 5
    break
  end
end

begin
  i += 1
  next if i == 2
  puts i
end while i < 5

begin
  j += 1
end until j == 2

for n in 1..5          # inclusive: 1, 2, 3, 4, 5
  puts n
end

for m in (0...4)       # exclusive: 0, 1, 2, 3
  puts m
end

3.times do |i|         # 0, 1, 2
  puts i
end

1.upto(4) do |n|       # 1, 2, 3, 4
  puts n
end

4.downto(2) do |d|     # 4, 3, 2
  puts d
end

1.step(9, 2) do |s|    # 1, 3, 5, 7, 9
  puts s
end
```

- `while cond [do] ... end` repeats while `cond` is `Bool` true.
- `until cond [do] ... end` repeats while `cond` is `Bool` false.
- `loop [do] ... end` is an infinite loop; exit it with `break` (nesting `if`/`case`).
- `begin ... end while cond` / `begin ... end until cond` are post-test loops: the body runs
  at least once, then the condition decides whether to repeat.
- `for var in [ ( ] start..end [ ) ] [do] ... end` is a numeric inclusive range loop;
  `start...end` is exclusive. Endpoints must be the same integer type (`Int`/`Int64` or
  `Int32`; literals adapt). Endpoint expressions are evaluated once, the loop increments by 1,
  and an empty range (`start > end`) runs zero times. The loop variable is scoped to `for`.
- Integer receiver block loops (statement-only, optional single block parameter):
  - `n.times do |i| ... end`: `i` runs `0...n` (exclusive).
  - `start.upto(limit) do |i| ... end`: inclusive ascending; empty when `start > limit`.
  - `start.downto(limit) do |i| ... end`: inclusive descending; empty when `start < limit`.
  - `start.step(limit[, step]) do |i| ... end`: step defaults to `1`; nonzero literal step
    is required semantically (runtime zero step runs zero iterations); positive/negative
    steps check the matching bound and use overflow-checked addition. Receiver, limit, and
    step use the same integer type with literal adaptation.
  For all of these, the receiver/limit/step expressions are evaluated once, the block
  variable (if present) is scoped to the loop, and `n <= 0`/empty directions run zero times.
- `do` after loop headers is optional; newline (or `;`) separates header from body.
- `break`, `continue`/`next` (synonyms), and `redo` target the innermost loop and are compile
  errors outside loops. `break` exits; `continue`/`next` starts the next iteration (for
  counted loops this still advances/checks the bound); `redo` repeats the current iteration
  without re-evaluating a `while`/`until` condition or advancing a counted loop.
- `.each`/other non-integer iterator blocks, `{}` blocks, Range values outside `for`, and
  first-class closure values are not supported in v0.

### Case / switch

```stone
case n
when 1, 2
  puts "low"
when 3
  puts "three"
else
  puts "other"
end

label = case s
when "abc", "def"
  "letters"
else
  "unknown"
end

kind = case
when x < 0
  "neg"
when x == 0
  "zero"
else
  "pos"
end
```

- `case subject` supports value patterns for `Int`/`Int64`, `Int32`, `Float`/`Float64`,
  `Bool`, and `String`; `when` accepts comma-separated alternative values and matches use
  `==` semantics. The subject is evaluated once.
- `case` without a subject (`case when cond ...`) tests `Bool` conditions.
- With a union-typed subject, `when Type` patterns use the tagged union dispatch and
  narrowing described in §7.3; multiple union types in one `when` do not narrow.
- `case` is also an expression (`x = case ... when ... else ... end`); expression form
  requires an `else` unless union type cases exhaust all members, and each branch must
  produce a value. Statement form allows omitting `else` (unmatched does nothing).

### Return and implicit return

- `return expr` returns a value; `return` alone returns from a `Void` function.
- A non-void function may end with an expression, assignment, `if`/`unless`, or `case`
  statement as its final value; that value is returned.
- `if`/`case` expressions require `else` and produce a value only from expression-valued
  branches (a branch ending in `return` terminates rather than producing a value in v0).
- If a non-void function can fall through without returning, compilation fails.
- At script top level, `return` without a value ends the script (exit 0); returning a value
  there is an error. Scripts normally never need `return`.

### Assignments and locals

- `x = expr` infers a new local if `x` is not in scope, otherwise assigns to it after
  coercing to its existing type.
- `x : Type = expr` declares/changes a local with an explicit type.
- `+= -= *= /= %=` apply the matching binary operator to the current value; supported for
  locals and `@fields` (not member fields) in v0.
- Scopes are lexical for locals: locals declared in an `if`/`unless`/`while`/`until`/
  `begin`/`loop`/`for`/iterator-`do`/`case` branch do not escape that branch; outer locals
  remain assignable. Loop variables are scoped to their loop/block.

---

## 9. Expressions and builtins

- Precedence from high to low: unary `- !`; `* / %`; `+ -`; `< <= > >=`; `== !=`; `&&`;
  `||`. All binary operators are left-associative.
- `&&` and `||` short-circuit and return `Bool`; their operands must be `Bool`.
- `!` requires `Bool`; unary `-` requires numeric.
- Numeric arithmetic follows the operand type (`Int64`, `Int32`, `Float64`); no mixed
  numeric operations.
- Comparisons require matching operand types; float comparisons use IEEE semantics;
  strings support `+` (concatenation), `==`, and `!=` (runtime byte equality).
- String interpolation `"text #{expr}"` supports `String`, `Int32`, `Int64`, `Float64`, and
  `Bool` expressions (converted via runtime string helpers).
- `puts expr` prints one value of type `String`, `Int32`, `Int64`, `Float64`, or `Bool`
  followed by a newline; returns `Void`. Floats print with `%.15g`; booleans as
  `true`/`false`.
- `Module.new(args)` constructs a module object and invokes `initialize`.
- `@field` is valid only inside instance methods/initializers (including mixin methods
  compiled for a receiver). `self` is available there.

---

## 10. Error handling

stone keeps explicit value-based errors (`Result`/`Option`/`try`/`panic`) and also provides
Ruby-style exceptions (`raise`/`rescue`/`ensure`) backed by runtime `setjmp`/`longjmp`
handlers. Exceptions can be raised across function and method calls and caught at a
`begin ... rescue ... ensure ... end` block:
```stone
begin
  risky()
rescue => e
  puts "caught: #{e}"
ensure
  puts "done"
end
```
`raise "message"` raises a String exception; bare `raise` re-raises the current exception.
One `rescue => e` clause (with `e : String`) and one optional `ensure` clause are supported.
`ensure` runs on normal completion, on caught exceptions, and before propagation to an outer
handler. Uncaught exceptions print `Unhandled exception: <message>` to stderr and fail the
current process; the main process exits 1, while worker processes are contained by the
process runtime. Handler state travels with the process across scheduler threads.

```stone
module ParseError
  msg : String
  def initialize(@msg : String)
  end
end

def parse(x : String) : Result(Int, ParseError)
  if x == ""
    Err(ParseError.new("empty"))
  else
    Ok(42)
  end
end

def run(x : String) : Result(Int, ParseError)
  n = try parse(x)       # returns Err early from run
  Ok(n + 1)
end

r = run("")
if r.ok?
  puts r.value
else
  puts r.error.msg
end

opt : Option(Int) = None
if opt.some?
  puts opt.unwrap
end
```

### Builtin types and constructors

- `Result(T, E)` and `Option(T)` are builtin generic types (can nest, e.g.
  `Result(Option(Int), String)`). Payload types may be any non-`Void` value type:
  scalars, `String`, modules/unions, `Result`, `Option`.
- Constructors are `Ok(value)`, `Err(error)`, `Some(value)`, and `None`. They require an
  expected type context (function return type, parameter type, annotated local/field,
  assignment/branch target) so both generic arguments are inferred; e.g.
  `r : Result(Int, String) = Ok(1)`. `r = Ok(1)` without a context is a compile error.
- Payloads are stored bit-exactly in a GC box (integers sign/zero-extended, floats
  bitcast, references stored as pointer bits); constructors/method accessors are
  type-checked and restore the static payload type.

### Methods

- `Result(T, E)`: `ok? : Bool`, `err? : Bool`, `value : T` / `unwrap : T` (panics with
  `unwrap on Err` if `Err`), `error : E` / `unwrap_err : E` (panics with
  `unwrap_err on Ok` if `Ok`).
- `Option(T)`: `some? : Bool`, `none? : Bool`, `value : T` / `unwrap : T` (panics with
  `unwrap on None` if `None`).

### `try` propagation

- `try expr` evaluates `expr`, which must be `Result(T, E)` or `Option(T)`.
- For `Result`, the enclosing function must return `Result(T2, E)` with the same error
  type `E`; on `Err` the error box is returned immediately, on `Ok` the expression yields
  `T`.
- For `Option`, the enclosing function must return `Option(T2)`; on `None` it returns
  immediately, on `Some` it yields `T`.
- Violations (non-Result/Option operand, wrong enclosing return type, mismatched error
  type) are compile errors.

### `panic`

- `panic(message : String)` prints `panic: <message>` to stderr and fails the current
  process (the main process exits with status 1; worker failures are contained); the
  compiler treats the following path as terminated (usable as a final function expression
  or inside branches). Failed `unwrap`/`unwrap_err` use the same runtime panic.

---

## 11. Runtime and garbage collection

- Runtime (`runtime/runtime.c` + `runtime/runtime.h`) is C linked into every executable.
- GC is the Boehm conservative non-moving collector (`libgc`): allocations via
  `GC_MALLOC`/`GC_MALLOC_ATOMIC`; `stone_alloc` returns zeroed memory; cycles are traced and
  collected; there are no finalizers/destructors and no manual free.
- Module instances, strings, string interpolation results, and union boxes are GC-managed.
- Because Boehm is conservative and non-moving, raw pointers into managed memory remain
  stable (useful for future C FFI).
- Runtime helpers: allocation, string create/concat/equality, int/float/bool to string,
  `puts` variants, union box creation; all symbols are declared in `runtime.h` and marked
  extern/foreign in tinygen.
- v0 has no threads, fibers, async runtime, or exceptions. Top-level script statements run
  on the main thread and exit 0; an explicit fallback `def main : Int` returns its `Int`
  result as exit status.

---

## 12. Compilation model

```
.stone files
  → lexer (compiler/lexer.c)
  → recursive-descent parser → AST (compiler/parser.c, compiler/stonec.h)
  → module/alias resolution + mixin flattening + ivar validation
  → integrated type checker + tinygen IR emitter (compiler/codegen.c)
       - monomorphizes generic functions
       - lazily discovers/queues concrete functions and methods
  → tinygen module (vendored, C99 backend library)
       → native object (ELF/Mach-O/COFF per host target)  [default]
       → C99 source                                      [--release / --emit-c]
  → link with C runtime + Boehm GC (cc ... -lgc)
```

- `stonec` (C11) links tinygen statically (`build/tinygen.o`); the runtime is prebuilt into
  `build/runtime.o` for native-object links and compiled directly from source in
  `--release` mode with `-O2`.
- Top-level script statements become an implicit `stone_main` procedure (returning 0), or an
  explicit `def main : Int` is used when there are no top-level statements.
- Every source function/type method/module method becomes a direct tinygen procedure with
  a static signature. No runtime symbol resolution, reflection, or interpreter is involved.
- Native tinygen output uses the host target; release C99 output is ABI-sensitive to the C
  compiler, as documented by tinygen. For exact C layout/FFI work, future front-end
  features should use concrete native targets.

---

## 13. Complete v0 grammar summary

```
program      := { top_level }
top_level    := require_decl | module_decl | alias_decl | function_def
              | "extend" qname { "," qname } | statement
qname        := IDENT { "::" IDENT }
type_name    := qname ["(" type_name { "," type_name } ")"]
require_decl := "require" STRING NEWLINE
alias_decl   := "alias" qname "=" type_name { "|" type_name } NEWLINE
function_def := "def" IDENT ["(" params? ")"] [":" type_name] generic_clause? body "end"
generic_clause := "forall" IDENT { "," IDENT }
                  [ "where" constraint { "," constraint } ]
constraint   := IDENT "includes" IDENT
string_lit   := '"' ... '"' | "'" ... "'"
symbol_lit   := ":" IDENT
params       := param { "," param }
param        := ["@"] IDENT ":" type_name
module_decl  := "module" qname NEWLINE { module_item } "end"
module_item  := "include" qname { "," qname }
              | "extend" qname { "," qname }
              | module_decl
              | IDENT ":" type_name
              | "def" ["self" "."] IDENT ["(" params? ")"] [":" type_name] body "end"
body         := { statement }
statement    := "if" expr body { "elsif" expr body } [ "else" body ] "end"
              | "unless" expr body [ "else" body ] "end"
              | "while" expr ["do"] body "end"
              | "until" expr ["do"] body "end"
              | "loop" ["do"] body "end"
              | "begin" body "end" ("while" | "until") expr
              | "for" IDENT "in" ["("] expr (".." | "...") expr [")"] ["do"] body "end"
              | expr "." ("times" ["()"] | ("upto" | "downto") "(" expr ")"
                         | "step" "(" expr ["," expr] ")")
                "do" [ "|" IDENT "|" ] body "end"
              | "case" [ expr ] { "when" expr { "," expr } body } [ "else" body ] "end"
              | "return" [ expr ]
              | "yield" [ "(" args? ")" | bare_args ]
              | "break" | "continue" | "next" | "redo"
              | "puts" expr                       # no-paren builtin form
              | IDENT ":" type_name "=" expr      # explicit local
              | expr ( assign_op expr )?          # assignment or expression stmt
              | statement ("if" | "unless" | "while" | "until") expr   # modifier
assign_op    := "=" | "+=" | "-=" | "*=" | "/=" | "%="
expr         := expr "?" expr ":" expr | binary expression over unary / postfix / primary
primary      := INT | FLOAT | STRING
              | "true" | "false" | "self"
              | qname | IDENT "(" args? ")" | IDENT bare_args
              | "yield" [ "(" args? ")" | bare_args ]
              | "@" IDENT
              | "(" expr ")"
              | "if" expr body { "elsif" expr body } [ "else" body ] "end"
              | "unless" expr body [ "else" body ] "end"
              | "case" [ expr ] { "when" expr { "," expr } body } [ "else" body ] "end"
              | "try" unary
              | "Ok" "(" expr ")" | "Err" "(" expr ")" | "Some" "(" expr ")" | "None"
postfix      := primary { "::" IDENT | "." IDENT "(" args? ")" | "." IDENT }
bare_args    := (literal | IDENT | "@" IDENT) { "," expr }   # same line
do_block     := call_expr "do" [ "|" IDENT { "," IDENT } "|" ] body "end"
```

Keywords are contextual identifiers; newlines are significant outside parentheses.

---

## 14. Implementation status and roadmap

### Implemented in v0 (verified by `make test`)

- C11 compiler (`compiler/`) + C runtime (`runtime/`) + vendored tinygen backend.
- Ruby/Crystal-style top-level script entry point (no `main` or `return 0` required);
  explicit `def main : Int` fallback when the program has no top-level statements.
- Top-level compile-time `require` with file deduplication and duplicate-declaration errors;
  bare `require "name"` resolves installed chips (`chips/<name>/src/<name>.stone`);
  `require "std"` / `require "std/<module>"` resolves the built-in minimal standard library.
- Nested modules / `::` namespaces with qualified access, lexical name lookup, qualified
  types/includes/extends/constraints, and nested module declarations.
- `chips` package manager (`build/chips`): `chips.yml` manifest, `chips.lock` commit lock,
  `init`/`install`/`update`/`list`/`version`, GitHub or git dependencies, transitive
  dependency installation into `chips/`, semver-ish tag preference `v<version>`.
- Minimal standard library under `std/`: `Std::Math`, `Std::String`, `Std::Assert`,
  `Std::Json`, `Std::Sqlite`, `Std::Redis`, `Std::Http` (epoll HTTP/1.1 + Crystal-style
  `Server.new do |context| ... end` / `bind_tcp` / `listen` API), loaded via `require "std"` or
  `require "std/<module>"` with compiler-root resolution.
- Built-in `String` methods (`length`/`size`, `byte_at`, `substring`, `contains`,
  `starts_with`, `ends_with`, `index_of`).
- Generic synchronous blocks (`call do |x| ... end`, `yield`, block parameters/return values,
  outer-local capture with mutation copy-back, captured `self`/fields, block-taking
  `Module.new` initializers), plus Crystal-style HTTP handler blocks compiled to C callbacks;
  static string literals emitted as zero-allocation NUL-terminated constants.
- HTTP worker threads registered with Boehm GC (`GC_pthread_create`); request/query strings
  are stack views and small responses reuse a per-connection buffer to avoid per-request
  allocations.
- `module` as GC reference object, namespace, and stateless mixin; `include`/`extend`.
- Fields, `initialize` with `@param` shorthand, `.new`, instance methods, `@field`, `self`,
  type methods, `.field` access/write.
- Builtin types `Int`/`Int64`, `Int32`, `Float`/`Float64`, `Bool`, `String`, `Void`,
  `Result(T, E)`, `Option(T)`, `Array(T)`, `Slice(T)`, `Hash(K, V)`, `Proc(Args..., Ret)`.
- Generic functions `forall T`, generic methods and type methods, generic modules
  `module Box(T)` with instantiation and field/method/local type substitution, inference,
  monomorphization, `where T includes M` constraints and compile-time violation diagnostics.
- Arrays, slices, hashes: literals, `Array(T).new(length[, value])` preallocated
  constructor (an empty array with no arguments; scalar/String defaults are zero/empty),
  indexing/assignment (including compound assignment), slices `a[lo..hi]`/`a[lo...hi]`,
  `.length`/`.size`/`.empty?`/`.clear`, `Array#push`/`#pop`, `Hash#has?`/`#key?`/
  `#delete`, and `.each` iteration for all three. Generated C uses inline checked
  array fast paths; bounds failures call the runtime panic path.
- First-class closures/procs (`proc do ... end`, `Proc(...)`, `.call`, captured locals/self
  with persistent mutation and auto block-to-Proc conversion), block forwarding, and
  `.each` callbacks.
- Field default initializers, module reopening/partial declarations, visibility
  (`private`/`protected`/`public` methods), and optional/keyword-only parameters with
  defaults and named-call binding (`a: value`).
- Exception handling: `raise` (message or re-raise), `begin ... rescue => e ... ensure ...
  end`, raise across calls, and uncaught-exception diagnostics.
- Tagged union aliases and `case`/`when` narrowing with runtime tags.
- Full conditionals: `if/elsif/else`, `unless/else`, expression-valued `if`/`unless`, ternary
  `?:`, statement modifiers (`if`/`unless`/`while`/`until`) and implicit return of trailing
  if/assignment expressions.
- Full switch/case: value patterns (Int/Int32/Float/Bool/String, comma lists), subjectless
  `case when cond`, union type patterns (single or comma lists), `case` expressions with
  required else unless exhaustive, and `else`.
- Full loop set: `while`, `until`, `loop`, numeric `for ..`/`...` ranges, post-test
  `begin ... end while/until`, and integer iterator blocks `.times`/`.upto`/`.downto`/`.step`
  (with `break`, `continue`/`next`, and exact `redo`).
- `return`, implicit final value return, arity/type checking, branch/local scoping.
- Value-based error handling: `Result(T, E)`/`Option(T)`, `Ok`/`Err`/`Some`/`None`,
  `ok?`/`err?`/`some?`/`none?`, `value`/`unwrap`/`error`/`unwrap_err`, `try` propagation
  (Result and Option), and fatal `panic`/runtime unwrap panics.
- String literals, escapes, interpolation, `+`, `==`, `!=`; `puts` for String/int/float/bool.
- Boehm GC runtime with zeroed allocation, strings, union boxes, process exit from `main`.
- Default tinygen native object builds, `--release` C99 `-O2` builds, `--emit-c`, and
  no-link type checking via `--check`.
- Rust-style rich diagnostics: `error: message`, `--> file:line:column`, source line with
  line-number gutter and caret span; multi-file `require` diagnostics map global lines back
  to the originating file; parser/lexer and quoted semantic names get precise columns.
- `--json-diagnostics` machine-readable diagnostics (`severity`, `message`, `file`, `line`,
  `column`, `length`, `lineText`).
- `build/stone-lsp`: stdio JSON-RPC language server with full-text sync, diagnostics pushed
  on open/change, hover, go-to-definition, document symbols, and keyword/builtin completion.
- Tree-sitter grammar plus highlight queries under `editors/tree-sitter-stone/`.
- Crystal-style spec framework (`require "spec"`, `stone spec`): `describe`/`context`,
  `it`, `before_all`/`after_all`/`before_each`/`after_each`, `pending`/`skip`,
  `expect(x).to` / `.not_to` matchers (`eq`, `be_true`, `be_false`, `contain`,
  `start_with`, `end_with`, `be_empty`, `be_close`, `raise_error`), `expect_raises`,
  filtering (`-e`), `--fail-fast`, `--verbose`, Crystal-like failure/error reporting and
  nonzero exit status. The suite lives in `spec/**/*_spec.stone` and runs via `make test`
  (`./build/stone spec`, alias of `./build/stonec spec`).
  Positive tests for hello, polymorphism (native + release), control flow, required files,
  primitives/features (Int32, Float, Bool, fields, compound assignment, interpolation,
  comparisons), all Ruby-style loops (native + release), conditionals/ternary/expression
  if/case/switches (native + release), union switches (native + release), error handling
  (native + release), namespace/qualified-name tests (native + release), panic/unwrap
  runtime failures, explicit-main exit status, generic module include substitution;
  `spec/chips_spec.stone` covers install/transitive/lock/update/list/init via local git
  repos; `spec/std_spec.stone` covers the core std modules in native/release modes,
  individual submodule loading, assertion and negative-exponent panics, and missing std
  module diagnostics; `spec/extended_std_spec.stone` covers String methods, JSON
  parse/build/stringify/errors (including release), SQLite, Redis (when reachable), and
  the Crystal-style HTTP context handler (dynamic path/query/status/print, bind_tcp
  output, clean max-request shutdown); `spec/tooling_spec.stone` covers diagnostics, LSP,
  formatter, linter and tree-sitter; `spec/web_spec.stone` covers the web framework and
  `spec/spec_spec.stone` covers the spec runner itself; negative tests for
  constraint violation, missing mixin field, conflicting mixin methods, bad union member,
  `break`/`redo` outside a loop, non-integer `for` range, non-integer `.times` receiver,
  missing expression-else, zero step, `unless elsif`, unsupported module value-case subject,
  missing constructor context, and invalid `try` usage.

### Not in v0 (roadmap toward full C parity / fuller Ruby-like language)

- **Low-level/C features:** pointers, pointer arithmetic, fixed arrays `[N]T`,
  packed value modules/`struct`-like by-value records,
  untagged C unions/bitfields, unsigned and other integer widths (`UInt8`...), `Float32`,
  explicit casts, `nil`/optional types, raw memory allocation/free APIs, atomics/intrinsics.
- **C interop:** `lib`/`extern` declarations, varargs, attributes/alignment, `@[Link]`,
  header/ABI bindgen, calling arbitrary C functions/libraries, C callbacks.
- **Generics/modules:** constrained module generics, explicit type-argument call syntax
  beyond module instantiation, alias to generic instantiations, packing/generics layout.
- **Object model:** exhaustiveness diagnostics for value cases, and more granular trait
  features (generic trait methods, block/yield dispatch through trait values).
- **Expressions/runtime:** `print`/format, `to_s` protocol, exception hierarchy/multiple
  rescue clauses, threading/fibers, async/event loop runtime.
- Streaming HTTP: `Std::Http::Context#start_stream` and `#start_websocket`; `Std::Http::Stream`;
  SSE and WebSocket frame support; cleartext HTTP/2 via libnghttp2.
- Crypto: SHA-1 hex, random hex, AES-256-GCM encrypt/decrypt; `Std::Time.now_ms`/`sleep_ms`.
- **Tooling:** richer package resolution/semver constraints, multi-file module
  namespacing/binary builds, DWARF/line-table debug info for generated binaries, compiler
  optimization passes beyond tinygen C release, profiler, incremental/LSP type checking with
  AST-accurate spans for every semantic error.

The design constraint remains: C-level capabilities are added without classes/inheritance;
the single `module` construct can later gain a `packed`/value modifier for inline C-layout
records; trait modules already provide contract checking and open-world interface-style
values without reintroducing subclassing.

---

## 15. Diagnostics, LSP, and editor tooling

### Compiler diagnostics

`stonec` prints human-readable diagnostics to stderr:

```text
error: unknown variable 'unknown_var'
 --> /tmp/diag_probe.stone:3:8
  |
3 |   puts unknown_var
  |        ^^^^^^^^^^^
```

- File and line come from a source map that tracks every compiled file independently, so
  errors inside `require`d files point at that file and its local line number.
- Parser/lexer errors and semantic errors whose message quotes an identifier/field/type use
  the token's exact column and length where available.
- `--json-diagnostics` instead writes one JSON object per line:

```json
{"severity":"error","message":"unknown variable 'unknown_var'","file":"/tmp/diag_probe.stone","line":3,"column":8,"length":11,"lineText":"  puts unknown_var"}
```

`--check` performs parsing, `require` resolution, and type checking without emitting C or
linking, which makes it suitable for editors and CI.

### `stone-lsp`

`build/stone-lsp` speaks LSP over stdio using `Content-Length` framing. It detects a project
entrypoint (`app.stone`/`main.stone` in the directory tree) that actually requires the open
module (following both file and directory requires), checks that project with `stonec --check
--library --json-diagnostics --override <open-path> <temp-copy>`, and publishes diagnostics
belonging to the open file. Standalone
library files are checked with `--library`, so module-only files do not report “no top-level
statements and no def main”. Diagnostics are published on `didOpen` and `didChange`.
Supported capabilities:

- `textDocumentSync` (full change, open/close)
- `textDocument/publishDiagnostics` (lint diagnostics immediately on change; compiler
  diagnostics asynchronously after a 300 ms idle debounce and on save, so edits and
  format-on-save requests never wait for a project typecheck)
- `textDocument/hover` (keyword/builtin/declaration help, including `abstract`, `forall`,
  `where`, `includes`, `rescue`, `ensure`, `raise`, loop controls, and visibility keywords)
- `textDocument/definition` (nested/qualified module, def, alias, and local assignments;
  resolves both `Outer::Inner` and short suffixes, handles `private`/`protected`/`public`
  and `abstract def` prefixes, searches open buffers, files in the project `src` tree,
  std modules, and follows file and directory `require` / `require "std/..."` paths)
- `textDocument/documentSymbol` (nested qualified modules, functions/methods including
  visibility and `abstract def`, and aliases)
- `textDocument/completion` (keywords and builtins)

It locates the compiler via `STONE_LSP_STONEC` or a `stonec` binary next to itself.
Lint diagnostics are published with `source: "stone-lint"` and severity warning.
`textDocument/formatting` is supported (`documentFormattingProvider: true`) and handled
immediately even while a background compiler check is running. A project entrypoint is
cached per open document; the compiler runs in a child process and is cancelled/replaced
when the buffer changes again.
Compiler-side support for project checks lives in `--check --library` and `--override
<path> <source>`; the override keeps diagnostics and relative `require` resolution anchored
to the real path while compiling the unsaved buffer text.

### Formatter and linter (`stonefmt`)

`build/stonefmt` applies a deterministic RuboCop-flavored layout:

- 2-space block indentation (`module`/`def`/`if`/`unless`/`while`/`until`/`for`/`case`/
  `begin`/`loop`/`do ... end`), with `else`/`elsif`/`when` aligned to the opener and `end`
  aligned to its block.
- Single spaces around binary operators and assignments, after commas, around `:` type
  annotations, and around ternary `? :`; unary `-`/`+`/`!` stay tight.
- No space before `,`/`)`/`]`/`.`/`::`/range `..`/`...`; one space after `,`; call/def
  parentheses stay attached; control keywords keep `if (cond)` spacing.
- `do |params|` block parameter spacing; union `|` remains spaced.
- Comments are re-indented, trailing whitespace is removed, inline comments get one space
  before `#`, bare `#comment` gets `# comment`, and CRLF becomes LF.
- An empty line is inserted before every `module` / `def` (including visibility and
  `abstract def`) declaration block, with attached leading doc comments kept together.
- An empty line is inserted after a guard clause (`return`, `raise`, `panic`, `break`,
  `continue`, `next`, `redo`) when another statement follows at the same indentation.
- Consecutive blank lines collapse to one; leading/trailing blank lines are dropped; the file
  ends with one newline.
- String literals (including interpolation/multiline strings) and comment contents are
  preserved; malformed/unterminated strings leave the source unchanged.

```sh
build/stonefmt file.stone              # print formatted source to stdout
build/stonefmt -i file.stone           # rewrite in place (atomic temp+rename)
build/stonefmt --check file.stone      # exit 1 when formatting would change it
build/stonefmt --lint file.stone       # print lint warnings; exit 1 if any
```

Lint rules (`stone-lint`, adapted from RuboCop's Layout/Style/Lint/Naming departments):

- **Layout:** `TrailingWhitespace`, `Tab`, `IndentationWidth` (odd leading spaces),
  `EndOfLine` (CRLF), `EmptyLines` (consecutive blank lines), `TrailingEmptyLines`,
  `EmptyLineBetweenDefs` (methods and modules must be separated by an empty line; the
  formatter inserts one automatically, after leading doc comments too),
  `EmptyLineAfterGuardClause` (an early `return`/`raise`/`panic`/`break`/`continue`/
  `next`/`redo` must be followed by an empty line before code at the same indentation;
  the formatter inserts it automatically),
  `LineLength` (>120 Unicode chars on lines without string literals; stone has no
  heredocs, so HTML/SQL string lines are ignored), `EndOfFileNewline`, `LeadingCommentSpace`,
  `SpaceBeforeComment`, `EmptyComment`, `ExtraSpacing`, `SpaceAroundOperators`,
  `SpaceAfterComma`, `SpaceBeforeComma`, `SpaceAfterColon`,
  `SpaceAfterKeyword`, `SpaceInsideParens`, `SpaceAroundBlockParameters`.
- **Style:** `Semicolon`, `DefWithParentheses`, `NegatedIf`, `NumericLiterals`,
  `RedundantSelf`, `CaseLikeIf` (an `if`/`elsif` chain comparing the same variable with
  `==` literals), `IfUnlessModifier` (single-line `if`/`unless` bodies, excluding
  expression-valued conditionals and suggestions over 120 chars), `UnlessElse`,
  `MethodCallWithoutArgsParentheses` (write `call`, not `call()`),
  `OneModulePerFile` (one main module per file and at most one nested module inside a
  module; nested modules may be declared inside modules. Disable per file with
  `# stonefmt: disable Style/OneModulePerFile`).
- **Metrics (opt-in):** set `STONE_LINT_METRICS=1` to enable `MethodLength` (max 10 code
  lines), `CyclomaticComplexity` (max 7), `AbcSize` (max 17), and `ParameterLists`
  (max 5 parameters). stone's module/rendering style makes these advisory rather than
  default lint failures.
- **Naming:** `MethodName` (snake_case), `ClassAndModuleCamelCase`, `VariableName`
  (snake_case on `name = ...`).
- **Lint:** `LiteralAsCondition`, `BinaryOperatorWithIdenticalOperands`,
  `SelfAssignment` (exact `x = x`, not `i = i + 1`), `Void` (bare local/literal expressions
  in non-final position), `ConsecutiveDuplicateLines` (one warning per run of identical
  consecutive code lines; ignores comments, structural closers/branches, `yield`, and
  HTML-builder lines containing `"<...`).

Neovim config enables formatting on save for `*.stone` when the `stone` LSP client is
attached; the LSP advertises `documentFormattingProvider` and returns a full-document
`TextEdit` only when formatting changes the buffer.

### Tree-sitter

`editors/tree-sitter-stone/` contains `grammar.js`, generated parser sources, and
`queries/highlights.scm`. The grammar covers the full stone surface syntax: nested/qualified
modules and traits, generic parameters and constraints, all control-flow forms, postfix
`if`/`unless`/`while`/`until` modifiers, parenthesized calls, parentheses-free command calls,
blocks/iterators, collections/indexing/slices, interpolation strings, unary/binary/ternary
operators, and newline/semicolon statement boundaries. Highlights cover keywords, module and
type names (qualified and CamelCase), function/method definitions and calls, parameters,
fields, properties, builtins, constants, operators, punctuation, strings, numbers, and
comments. `tree-sitter highlight --check -p . file.stone` validates captures.

```sh
cd editors/tree-sitter-stone
tree-sitter generate
tree-sitter parse ../../tests/cases/namespaces.stone
tree-sitter highlight --html -p . ../../examples/hello.stone > /tmp/stone.html
```

- Field-bearing mixins: `include` copies fields and initializer; own fields/methods win, duplicate field types must match.
