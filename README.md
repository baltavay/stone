# Stone

A statically typed, GC-managed language with Ruby-like syntax, compiled to native code.

```stone
puts "Hello, world!"
```

## Build

Requires a C11 compiler, `make`, Boehm GC (`libgc`), and SQLite (`libsqlite3`).

```sh
make
./build/stonec examples/hello.stone -o hello
./hello
```

Run the spec suite:

```sh
./build/stone spec
```

## Web

```stone
require "std/web"

app = Std::Web::Application.new
app.get("/users/:id") do |ctx|
  ctx.text("user " + ctx.path_param("id"))
end
app.run(3004)
```

## Language

- Modules, mixins, traits, generics
- `if` / `unless` / `case`, loops, blocks, procs
- `Array`, `Slice`, `Hash`, strings, symbols
- `Result`, `Option`, exceptions, `panic`
- Ruby-like operators and `#{}` string interpolation

## Standard library

`std/` includes JSON, YAML, SQLite, Redis, cache, HTTP, web, processes, and specs.

```stone
require "std"
require "std/http"
require "std/web"
```

## Tools

- `build/stonec` — compiler and type checker
- `build/stone` — spec runner
- `build/stonefmt` — formatter and linter
- `build/stone-lsp` — LSP server
- `build/chips` — package manager
- `editors/tree-sitter-stone/` — Tree-sitter grammar and highlighting

Package example:

```yaml
# chips.yml
name: myapp
version: 0.1.0
dependencies:
  mountain:
    git: git@github.com:baltavay/mountain.git
    branch: main
```

```sh
./build/chips install
```

```stone
require "mountain"
```
