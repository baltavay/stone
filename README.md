# Tash — Ruby-like compiled language

A statically typed, GC-managed, Ruby-syntax language (Crystal-inspired) compiled to native
code through tinygen. Modules are the single declaration kind: reference objects, namespaces,
and stateless mixins. No classes, no structs (yet), no inheritance, no runtime reflection.

```tash
# examples/hello.tash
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
unwrapping methods, `try` propagation, and fatal `panic`.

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

```tash
require "greeter"        # loads chips/greeter/src/greeter.tash
puts Greeter.message
```

A deliberately small standard library ships in `std/`:

```tash
require "std"                         # Math, String, Assert
# or: require "std/math" / "std/string" / "std/assert"

puts Std::Math.gcd(48, 18)            # 6
puts Std::String.repeat("ab", 3)      # ababab
Std::Assert.eq_int(4, 4, "math")
```

It covers basic integer/float math, string concatenation/repetition/equality, and
assertions. Other modules are expected to live in your project or in a chip; `std` stays
small. The compiler resolves `std` relative to its repository root (or `TASH_ROOT`), so it
works from any working directory.

Polymorphism is static generics/protocols plus tagged unions:

```tash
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

Requires C11 compiler, `make`, and Boehm GC (`libgc`).

```sh
make                     # build/tashc, build/chips, build/tash-lsp, build/runtime.o
./build/tashc examples/hello.tash -o hello
./hello
./build/tashc --release examples/polymorphism.tash -o poly   # tinygen C99 + cc -O2
./build/tashc --emit-c examples/hello.tash -o hello.c        # C only
./build/tashc --check examples/hello.tash                    # type-check only, no link
./build/tashc --check --json-diagnostics bad.tash            # machine-readable diagnostics
make test
```

Top-level statements are the script entry point (exit 0), like Crystal/Ruby. If a program
has no top-level statements, an explicit `def main : Int` is used and its return value is
the process exit status.

## Diagnostics and editor tooling

Compiler errors include file/line/column, the source line, and a caret span, including
errors in `require`d files; `--json-diagnostics` emits the same information as JSON.
`build/tash-lsp` is a stdio LSP server (diagnostics, hover, definition, document symbols,
completion), and `editors/tree-sitter-tash/` provides the Tree-sitter grammar and
highlight queries for `.tash`.

## Branches and releases

Development happens on `dev`. Release versions live on `master`, starting at `v0.1`
(when ready; not yet released).

## Layout

- `compiler/` — C11 compiler: lexer, parser, AST, type checker + tinygen codegen
- `runtime/` — C runtime with Boehm GC, strings, union boxes, `puts` helpers
- `std/` — minimal standard library modules (`Std::Math`, `Std::String`, `Std::Assert`)
- `tools/` — `chips` package manager and `tash-lsp` language server
- `editors/tree-sitter-tash/` — Tree-sitter grammar, generated parser, and highlight queries
- `vendor/tinygen/` — vendored tinygen AOT backend (zlib license)
- `docs/LANGUAGE.md` — full language reference, grammar, semantics, implementation status,
  tooling, and C-parity roadmap
- `examples/`, `tests/` — runnable examples and test suite
