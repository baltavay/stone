; Syntax highlighting for stone

(comment) @comment

(string) @string
(integer) @number
(float) @number
(boolean) @constant.builtin
(none_literal) @constant.builtin
(identifier) @variable
((identifier) @type
 (#match? @type "^[A-Z]"))

; Punctuation and operators
[
  "(" ")" "[" "]" "{" "}"
] @punctuation.bracket

[
  "," ":" "." "::" "@"
] @punctuation.delimiter

[
  "=" "+=" "-=" "*=" "/=" "%="
  "+" "-" "*" "/" "%"
  "==" "!=" "<" "<=" ">" ">=" "&&" "||" "!"
  "?" ".." "..." "=>" "|"
] @operator

; Keywords
[
  "module" "def" "end" "include" "extend" "alias" "require"
  "if" "elsif" "else" "unless" "while" "until" "loop" "for" "in"
  "begin" "do" "case" "when" "return" "continue" "next"
  "try" "forall" "where" "includes" "rescue" "ensure" "raise" "yield"
  "private" "public" "protected" "abstract"
] @keyword

(break_stmt) @keyword
(redo_stmt) @keyword
"self" @variable.builtin
"puts" @function.builtin

; Modules and types
(qualified_name (identifier) @type)
(include_stmt (type (qualified_name (identifier)) @type))
(extend_stmt (type (qualified_name (identifier)) @type))

; Function and method definitions
(function_def name: (identifier) @function)
(abstract_method name: (identifier) @function)

; Parameters and fields
(parameter name: (identifier) @variable.parameter)
(block_parameter (identifier) @variable.parameter)
(keyword_argument name: (identifier) @variable.parameter)
(for_stmt var: (identifier) @variable)
(begin_stmt error: (identifier) @variable)
(field_decl name: (identifier) @property)
(field_access name: (identifier) @property)

; Member and namespace access
(member_expression property: (identifier) @property)
(namespace_expression object: (identifier) @type)
(namespace_expression name: (identifier) @type)

; Calls and command-style calls
(call_expression function: (identifier) @function)
(call_expression function: (member_expression property: (identifier) @function))
(block_call_expression callee: (identifier) @function)
(block_call_expression callee: (member_expression property: (identifier) @function))
(block_call_expression callee: (namespace_expression name: (identifier) @function))
(command_target property: (identifier) @function)
(command_target name: (identifier) @type)
(command_argument (identifier) @variable)
(command_argument property: (identifier) @property)
(command_argument name: (identifier) @type)

; Built-in types and constructors
((identifier) @type.builtin
 (#any-of? @type.builtin
   "Int" "Int32" "Int64" "Float" "Float64" "Bool" "String" "Void"
   "Array" "Slice" "Hash" "Proc" "Result" "Option" "Self"))

((identifier) @function
 (#match? @function "\\?$"))

((identifier) @function.builtin
 (#any-of? @function.builtin
   "panic" "Ok" "Err" "Some" "None"))
