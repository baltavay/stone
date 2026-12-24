; Syntax highlighting for stone

(comment) @comment

(string) @string
(symbol) @string.special.symbol
(integer) @number
(float) @number
(boolean) @constant.builtin
(none_literal) @constant.builtin
(identifier) @variable
(percent_symbol_array (identifier) @string.special.symbol)
(percent_string_array (identifier) @string)
(percent_symbol_open) @punctuation.bracket
(percent_string_open) @punctuation.bracket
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
(keyword_argument name: (identifier) @string.special.symbol)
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
((command_target base: (identifier) @function)
 (#any-of? @function
   "before_action" "after_action" "around_action"
   "prepend_before_action" "append_before_action"
   "before_filter" "after_filter" "around_filter"
   "prepend_after_action" "append_after_action"
   "prepend_around_action" "append_around_action"
   "skip_before_action" "skip_after_action" "skip_around_action"
   "skip_action_callback" "skip_filter" "allow_unauthenticated_access"
   "validates" "scope" "belongs_to" "has_many" "has_one"
  "task"
  "table" "primary_key" "has_secure_password" "alias_attribute" "virtual"
   "create_table" "drop_table" "rename_table" "add_column" "remove_column"
   "rename_column" "add_index" "remove_index" "add_reference" "remove_reference"
   "execute" "root" "get" "post" "put" "patch" "delete" "resources" "resource"
   "namespace"))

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
