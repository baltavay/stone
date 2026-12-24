# stone — Ruby-like compiled language

A statically typed, GC-managed, Ruby-syntax language (Crystal-inspired) compiled to native
code through tinygen. Modules are the single declaration kind: reference objects, namespaces,
and stateless mixins. No classes, no structs (yet), no inheritance, no runtime reflection.

```stone
# examples/hello.stone
puts "Hello, world!"
```

Full Ruby-style control flow:
- conditionals: `if/elsif/else`, `unless/else`, ternary `?:`, expression-valued `if`/`unless`,
  and postfix modifiers (`stmt if/unless/while/until`)
- switch: value `case` (comma patterns, subjectless `case when`, expression form) and union
  type `case/when`
- loops: `while`/`until`, `loop do`, `begin ... end while/until`, numeric `for` ranges,
  `.times`/`.upto`/`.downto`/`.step do |i|`, with `break`, `continue`/`next`, and `redo`

Error handling: `Result(T, E)`/`Option(T)` with `Ok`/`Err`/`Some`/`None`, predicates and
unwrapping methods, `try` propagation, fatal `panic`, and Ruby-style exceptions
(`raise "message"`, `begin ... rescue => e ... ensure ... end`, re-raise, and unwinding
across calls).

Collections and closures: `Array(T)`, `Slice(T)`, and `Hash(K, V)` with literals, indexing,
slices, assignment, methods (`length`/`push`/`pop`/`has?`/`delete`/`clear`), and `.each`
blocks; first-class `Proc(Arg..., Ret)` closures (`proc do |x| ... end`, `.call`, captured
locals/`self` with persistent mutation), auto block-to-Proc conversion/forwarding.

Module traits: `abstract def` contracts inside modules, `include Trait` conformance,
generic traits (`Show(Int)`), default trait methods with signature-checked overrides,
trait-typed values (`x : Named`, `Array(Named)`) with whole-program type-id dispatch,
`is_a?`, trait `case` narrowing, and trait values in fields, collections, options,
procs, generic modules, and `where T includes` constraints.

Modules and arguments: generic functions/methods and generic modules (`module Box(T)`),
field defaults, reopening/partial declarations, method visibility
(`private`/`protected`/`public`), optional and keyword-only parameters with defaults, and
named call binding (`f(1, b: 2)`).

DSL-friendly syntax: top-level `extend Module` + parentheses-free calls (`greet "Bob", 2`),
and synchronous `do |x| ... end` blocks with `yield`, block parameters, return values,
outer-local capture, and block-taking `Module.new` initializers.

Tooling: `build/stone-lsp` (diagnostics, lint warnings, hover, definition across required
files, formatting) and `build/stonefmt` (RuboCop-style formatter: `stonefmt file.stone`,
`-i`, `--check`, `--lint`). Neovim formats `.stone` files on save via the LSP client.

Namespaces: nested modules (`module Outer; module Inner ... end; end` or
`module Outer::Inner`) with `Outer::Inner.member` access and lexical name resolution.

Packages are managed by **chips** (`build/chips`, modeled on Crystal shards):

```yaml
# chips.yml
name: myapp
version: 0.1.0
dependencies:
  greeter:
    github: owner/greeter
    version: 0.1.0
```

```sh
./build/chips install    # clones into chips/<name>/, writes chips.lock
```

```stone
require "greeter"        # loads chips/greeter/src/greeter.stone
puts Greeter.message
```

Directory requires recursively load every `.stone` file beneath a directory in sorted
order. A single Rails-style application manifest is enough for an app; source files do
not need their own `require` directives:

```stone
# src/application.stone
require "std/web"
require "./core"
require "./public"
require "./admin"
```

A deliberately small standard library ships in `std/`, organized by nested domain
(`core/`, `data/`, `system/`, `http/`, `web/`):

```stone
require "std"                         # umbrella
require "std/core"                    # canonical Std::Core::{Math,String,Assert}
require "std/math"                    # compatibility wrapper for Std::Math
# or: require "std/string" / "std/assert" / "std/data" / "std/http" / "std/web"

puts Std::Core::Math.gcd(48, 18)      # 6
puts Std::Math.gcd(48, 18)            # 6 (compatibility wrapper)
puts Std::Core::String.repeat("ab", 3) # ababab
Std::Core::Assert.eq_int(4, 4, "math")
```

It also includes runtime-backed modules for real programs:

- Language literals: double-quoted Strings with Ruby-style `#{}` / `#@field`
  interpolation, single-quoted non-interpolated Strings, and `:symbol` literals
  (`Symbol` type, equality, `case`, `Hash(Symbol, V)` keys, interpolation).
- `Std::Json` — strict parser, builder, typed fast accessors, stringify, escape
- `Std::Sqlite` — open/exec/query with materialized rows and typed accessors
- `Std::Cache` — in-process full-page cache with TTL and explicit clear
- `Std::Redis` — RESP2 TCP client (`cmd`, `get`, `set`, `del`)
- `Std::Http` — epoll HTTP/1.1 server with keep-alive, worker threads, request headers
  (`referer`, `user_agent`, `remote_addr`), security headers, and a Crystal-style
  `HTTP::Server.new do |context| ... end` handler API. Includes `Std::Http::Headers`
  (parse/get/set/add/remove/serialize), `Std::Http::Cookie` (`parse`, `build`,
  `expire`, value encoding), `Std::Http::CookieOptions`, `Std::Http::CookieJar`,
  `Std::Http::Status`, `Std::Http::Mime`, `Std::Http::Upload`,
  `Std::Http::Form` (url-encoded form parsing: `get`, `has?`, `all`, `on?`,
  `int_value`, `value`, `has_value?`, `all_values`), and
  `Std::Http::Multipart` (`boundary`, `field`, `file`, `fields`, `values`,
  `has_field?`, `has_file?`).
- `Std::Web` — Kemal/router.cr-style web framework on top of `Std::Http`: route table
  (`:param` and `*wildcard` matching, specificity, 405 `Allow`), scoped routers,
  middleware pipeline (`Std::Web::Middleware`), before/after/pre-routing hooks,
  request context (params/query/form/cookies/attributes, response headers, cookies with
  path/domain/max-age/secure/SameSite options, redirects, halts), static files, custom
  404/500 handlers, and `Application#run(port)`.
  Automatic `_method` form override (`Std::Web::MethodOverride`, POST
  `_method=patch|put|delete`), normalized paths and `path_under?` checks, and
  `form_param` support for multipart bodies.
  MVC bases: `Std::Web::Controller` (action request/response helpers),
  `Std::Web::View` (HTML escaping/attribute helpers) and `Std::Web::Model` (SQLite
  table gateway with query/scalar/find/count/insert/update/delete helpers)

```stone
require "std/web"

app = Std::Web::Application.new
app.get("/users/:id") do |ctx|
  ctx.text("user " + ctx.path_param("id"))
end
app.run(3004)
```

Low-level `Std::Http`:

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

The compiler resolves `std` relative to its repository root (or `STONE_ROOT`), so it works
from any working directory. `std` stays focused; other modules are expected in your project
or a chip.

Polymorphism is static generics/protocols plus tagged unions:

```stone
module Named
  def label : String
    "name=#{@name}"
  end
end

module Circle
  include Named
  name : String
  radius : Float
  def initialize(@name : String, @radius : Float)
  end
  def area : Float
    3.14159 * @radius * @radius
  end
end

alias Shape = Circle

def describe_one(x : T) : String forall T where T includes Named
  x.label
end

c = Circle.new("disk", 2.0)
s : Shape = c
puts describe_one(c)
puts s.area
```

## Build and run

Requires a C11 compiler, `make`, Boehm GC (`libgc`), and SQLite (`libsqlite3`).

```sh
make                     # build/stonec, build/chips, build/stone-lsp, runtime objects
make install             # install stonec, stone, chips, stone-lsp, stonefmt into ~/.local
./build/stonec examples/hello.stone -o hello
./hello
./build/stonec --release examples/polymorphism.stone -o poly   # tinygen C99 + cc -O2
./build/stonec --release examples/hello_web.stone -o build/hello_web
./build/hello_web &                                          # Crystal-style hello world on :8080
./build/stonec --emit-c examples/hello.stone -o hello.c        # C only
./build/stonec --check examples/hello.stone                    # type-check only, no link
./build/stonec --check --json-diagnostics bad.stone            # machine-readable diagnostics
./build/stone spec                                            # run the spec suite (like `crystal spec`)
make test
bash bench/hello_web.sh                                      # release hello world + oha benchmark
bash bench/algorithms/run.sh                                 # algorithms vs C/C++/Rust/Crystal/Zig
```

Successful `stonec` builds print a Cargo-style status line to stderr, for example
`Finished release build [optimized] in 0.79s` (suppressed with `--json-diagnostics`).

Lightweight processes (`Std::Process`) are available in every build, but preemptive
scheduling and process stack-limit checks are opt-in via the separate `Std::Beam` module:
`require "std/beam"` makes the compiler emit the per-function and per-loop
`stone_process_tick` checks for that program. Default builds omit those checks, so scripts,
benchmarks, and apps that only require `std/process` pay no per-call overhead. Use
`std/beam` when a long-running server needs BEAM-style fairness or process stack guards.

Top-level statements are the script entry point (exit 0), like Crystal/Ruby. If a program
has no top-level statements, an explicit `def main : Int` is used and its return value is
the process exit status.

## Spec tests

stone ships a Crystal-style spec framework (`require "spec"`):

```stone
require "spec"

describe "Math" do
  it "adds" do
    expect(1 + 1).to eq(2)
  end

  it "handles errors" do
    expect_raises("boom") do
      raise "boom"
    end
  end
end
```

Run all `spec/**/*_spec.stone` files with `./build/stone spec` (equivalently
`./build/stonec spec`), or pass explicit files/directories. Options: `--release`,
`--verbose`, `--fail-fast`, and `-e <pattern>` to filter examples. Spec binaries
exit nonzero on failures/errors and print a Crystal-like summary
(`N examples, N failures, N errors`). Matchers include `eq`, `be_true`,
`be_false`, `contain`, `start_with`, `end_with`, `be_empty`, `be_close`, and
`raise_error`, plus `not_to`/`to_not`. Hooks: `before_all`, `after_all`,
`before_each`, `after_each`; `pending`/`skip` mark pending examples.

## Diagnostics and editor tooling

Compiler errors include file/line/column, the source line, and a caret span, including
errors in `require`d files; `--json-diagnostics` emits the same information as JSON.
`build/stone-lsp` is a stdio LSP server (diagnostics, hover, nested-module definitions and
symbols, directory-require tracking, completion), and `editors/tree-sitter-stone/` provides
the Tree-sitter grammar and highlight queries for `.stone`.

## Branches and releases

Development happens on `dev`. Release versions live on `master`, starting at `v0.1`
(when ready; not yet released).

## Layout

- `compiler/` — C11 compiler: lexer, parser, AST, type checker + tinygen codegen
- `runtime/` — C runtime with Boehm GC, strings, union boxes, `puts` helpers
- `std/` — minimal standard library (`Math`, `String`, `Assert`, `Json`, `Sqlite`, `Redis`, `Http`, `Spec`)
- `runtime/std_runtime.c` — C runtime backing JSON, SQLite, Redis, epoll HTTP server
- `bench/hello_web.sh` — reproducible release hello-world HTTP benchmark
- `bench/algorithms/` — algorithmic benchmark against C, C++, Rust, Crystal, and Zig
- `tools/` — `chips` package manager, `stone-lsp` (nested-module-aware definitions/symbols,
  directory requires), and `stonefmt`
- `editors/tree-sitter-stone/` — Tree-sitter grammar, generated parser, and highlight queries
  (full stone syntax; `tree-sitter highlight --check -p . file.stone` validates captures)
- `vendor/tinygen/` — vendored tinygen AOT backend (zlib license)
- `docs/LANGUAGE.md` — full language reference, grammar, semantics, implementation status,
  tooling, and C-parity roadmap
- `examples/`, `tests/` — runnable examples and language fixtures
- `spec/` — real stone spec suite run by `stone spec`
