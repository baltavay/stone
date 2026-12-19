; Syntax highlighting for Tash

(comment) @comment

(string) @string
(integer) @number
(float) @number
(boolean) @constant.builtin

(type) @type
(qualified_name) @type

(identifier) @variable

[
  "module" "def" "end" "include" "extend" "alias" "require"
  "if" "elsif" "else" "unless" "while" "until" "loop" "for" "in"
  "begin" "do" "case" "when" "return" "continue" "next"
  "self" "true" "false" "try" "forall" "where" "includes"
  "rescue" "ensure" "raise" "private" "public" "protected" "abstract"
] @keyword

(break_stmt) @keyword
(redo_stmt) @keyword

(function_def name: (identifier) @function)
(module_def name: (qualified_name) @type)
(parameter name: (identifier) @variable.parameter)
(field_decl name: (identifier) @property)
(member_expression property: (identifier) @property)

[
  "=" "+=" "-=" "*=" "/=" "%="
    "+" "-" "*" "/" "%"
    "==" "!=" "<" "<=" ">" ">=" "&&" "||" "!" "?" ":" ".." "..." "=>"
] @operator
(field_access name: (identifier) @property)
(keyword_argument name: (identifier) @variable.parameter)
