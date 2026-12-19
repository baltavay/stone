# tree-sitter-tash

Tree-sitter grammar and highlight queries for Tash.

## Files

- `grammar.js` — full Tash grammar: nested/qualified modules and traits, generic
  parameters/constraints, all control-flow forms, postfix modifiers, parenthesized and
  parentheses-free command calls, blocks/iterators, collections, indexing/slices, strings,
  operators, and newline/semicolon statement boundaries.
- `queries/highlights.scm` — syntax highlighting captures (keywords, types/modules,
  functions/methods, parameters, fields/properties, builtins, operators, punctuation,
  literals, comments).
- `tree-sitter.json` — grammar metadata / file extension `.tash`
- `src/` — generated parser (`tree-sitter generate` output for ABI 14)

## Usage

```sh
cd editors/tree-sitter-tash
tree-sitter generate          # regenerate src/ after grammar.js edits
tree-sitter parse ../../tests/cases/namespaces.tash
tree-sitter highlight --html -p . ../../examples/hello.tash > /tmp/tash.html
```

If `tree-sitter` warns that no parser directories are configured, either point its config
at this directory (`tree-sitter init-config` then add the path) or pass `-p .` / use a
neovim-tree-sitter config that registers this grammar for `tash`.

For Neovim's built-in tree-sitter integration, add this directory to `parser_configs` and
map `tash` to the generated parser; for highlighting copy the captures from
`queries/highlights.scm` into your runtime `queries/tash/highlights.scm`. The language server
is `build/tash-lsp` (stdio JSON-RPC).
