function commaSep1(rule) {
  return seq(rule, repeat(seq(',', rule)));
}

function statements($) {
  return repeat(choice($._nl, seq($._statement, $._nl)));
}

function module_items($) {
  return repeat(choice($._nl, seq($._module_item, $._nl)));
}

module.exports = grammar({
  name: 'stone',

  // Newlines and `;` terminate statements in stone, so they are explicit
  // tokens; only horizontal whitespace and comments are extras.
  extras: $ => [/[ \t\r]/, $.comment],

  word: $ => $.identifier,

  reserved: {
    global: $ => [
      'module', 'def', 'end', 'include', 'extend', 'alias', 'require',
      'if', 'elsif', 'else', 'unless', 'while', 'until', 'loop', 'for', 'in',
      'begin', 'do', 'case', 'when', 'return', 'break', 'continue', 'next', 'redo',
      'self', 'true', 'false', 'try',
      'rescue', 'ensure', 'raise', 'yield', 'puts',
      'private', 'public', 'protected', 'abstract', 'None',
    ],
  },

  conflicts: $ => [
    [$.field_decl, $.typed_assignment],
    [$.type],
    [$.command_target, $.primary_expression],
  ],

  rules: {
    source_file: $ => seq(
      repeat(choice($._nl, seq($._top_level, $._nl))),
      optional($._top_level),
    ),

    _nl: $ => /\n+/,

    _top_level: $ => choice(
      $.require_stmt,
      $.extend_stmt,
      $.alias_decl,
      $.module_def,
      $.function_def,
      $._statement,
    ),

    comment: $ => token(prec(-1, /#.*/)),

    identifier: $ => /[A-Za-z_][A-Za-z0-9_]*[?!]?/,
    qualified_name: $ => seq($.identifier, repeat(seq('::', $.identifier))),

    require_stmt: $ => seq('require', field('path', $.string)),

    // ---------------- modules ----------------
    module_def: $ => seq(
      'module',
      field('name', $.qualified_name),
      optional($.module_type_parameters),
      module_items($),
      optional($._module_item),
      'end',
    ),

    module_type_parameters: $ => prec(2, seq(
      '(',
      optional($._nl),
      optional(commaSep1($.identifier)),
      optional($._nl),
      ')',
    )),

    _module_item: $ => choice(
      $.module_def,
      $.function_def,
      $.abstract_method,
      $.alias_decl,
      $.extend_stmt,
      $.field_decl,
      $.include_stmt,
      prec(-1, $.visibility),
      $._statement,
    ),

    include_stmt: $ => seq('include', commaSep1($.type)),
    extend_stmt: $ => seq('extend', commaSep1($.type)),

    abstract_method: $ => prec(1, seq(
      optional($.visibility),
      'abstract',
      optional($.visibility),
      'def',
      field('name', $.identifier),
      optional($.parameter_list),
      optional(seq(':', $.type)),
      optional($.generic_clause),
    )),

    field_decl: $ => seq(
      field('name', $.identifier),
      ':',
      field('type', $.type),
      optional(seq('=', field('default', $.expression))),
    ),

    function_def: $ => prec(1, seq(
      optional($.visibility),
      'def',
      optional(seq('self', '.')),
      field('name', $.identifier),
      optional($.parameter_list),
      optional(seq(':', $.type)),
      optional($.generic_clause),
      statements($),
      'end',
    )),

    visibility: $ => choice('private', 'public', 'protected'),

    parameter_list: $ => seq(
      '(',
      optional($._nl),
      optional(seq($._parameter_or_star, repeat(seq(',', optional($._nl), $._parameter_or_star)))),
      optional($._nl),
      ')',
    ),
    _parameter_or_star: $ => choice('*', $.parameter),
    parameter: $ => seq(
      optional('@'),
      field('name', $.identifier),
      ':',
      field('type', $.type),
      optional(seq('=', field('default', $.expression))),
    ),

    generic_clause: $ => seq(
      'forall',
      commaSep1($.identifier),
      optional(seq('where', commaSep1($.constraint))),
    ),
    constraint: $ => seq(
      field('tvar', $.identifier),
      'includes',
      field('mixin', $.qualified_name),
    ),

    alias_decl: $ => seq(
      'alias',
      field('name', $.qualified_name),
      '=',
      $.type,
      repeat1(seq('|', $.type)),
    ),

    type: $ => seq(
      $.qualified_name,
      optional(seq(
        '(',
        optional($._nl),
        optional(seq($.type, repeat(seq(',', optional($._nl), $.type)))),
        optional($._nl),
        ')',
      )),
    ),

    // ---------------- statements ----------------
    // Statements are newline-delimited (a `;` counts as a newline). A block
    // may end with a trailing newline, but two statements never share a line.
    _statement: $ => choice(
      $._statement_atom,
      $.modifier_statement,
    ),

    _statement_atom: $ => choice(
      $.while_stmt,
      $.until_stmt,
      $.loop_stmt,
      $.for_stmt,
      $.begin_stmt,
      $.return_stmt,
      $.break_stmt,
      $.continue_stmt,
      $.redo_stmt,
      $.puts_stmt,
      $.command_statement,
      $.typed_assignment,
      $.assignment,
      $.expression_statement,
    ),

    modifier_statement: $ => prec.right(2, seq(
      $._statement_atom,
      repeat1(seq(choice('if', 'unless', 'while', 'until'), $.expression)),
    )),

    while_stmt: $ => seq(
      'while',
      $.expression,
      optional('do'),
      statements($),
      'end',
    ),
    until_stmt: $ => seq(
      'until',
      $.expression,
      optional('do'),
      statements($),
      'end',
    ),
    loop_stmt: $ => seq(
      'loop',
      optional('do'),
      statements($),
      'end',
    ),
    for_stmt: $ => seq(
      'for',
      field('var', $.identifier),
      'in',
      optional('('),
      $.expression,
      choice('..', '...'),
      $.expression,
      optional(')'),
      optional('do'),
      statements($),
      'end',
    ),

    begin_stmt: $ => prec.right(2, seq(
      'begin',
      statements($),
      optional(seq(
        'rescue',
        optional($._nl),
        optional(seq('=>', field('error', $.identifier), optional($._nl))),
        statements($),
      )),
      optional(seq(
        'ensure',
        statements($),
      )),
      'end',
      optional(seq(choice('while', 'until'), $.expression)),
    )),

    when_clause: $ => seq(
      'when',
      commaSep1($.expression),
      statements($),
    ),
    return_stmt: $ => seq('return', optional($._return_expression)),
    break_stmt: $ => 'break',
    continue_stmt: $ => choice('continue', 'next'),
    redo_stmt: $ => 'redo',
    puts_stmt: $ => seq('puts', $.expression),

    // Parentheses-free command call: `push 4`, `print "text"`, `greet "Bob", 2`.
    // It is statement-level; nested value positions use parenthesized calls.
    command_statement: $ => seq(
      field('callee', $.command_target),
      $.command_argument,
      repeat(seq(',', $.command_argument)),
      optional($.block_do),
    ),

    command_target: $ => seq(
      field('base', $.identifier),
      repeat(choice(
        seq('::', field('name', $.identifier)),
        seq('.', field('property', $.identifier)),
      )),
    ),

    command_argument: $ => choice(
      $.keyword_argument,
      $.expression,
    ),

    typed_assignment: $ => seq(
      field('left', $.identifier),
      ':',
      field('type', $.type),
      '=',
      field('right', $.expression),
    ),

    assignment: $ => seq(
      field('left', choice(
        $.identifier,
        $.field_access,
        $.member_expression,
        $.index_expression,
      )),
      choice('=', '+=', '-=', '*=', '/=', '%='),
      field('right', $.expression),
    ),

    expression_statement: $ => $.expression,

    // ---------------- expressions ----------------
    expression: $ => choice(
      $.ternary_expression,
      $.binary_expression,
      $.unary_expression,
      $.try_expression,
      $.raise_expression,
      $.yield_expression,
      $.postfix_expression,
    ),

    _return_expression: $ => prec.left(2, seq(
      $._return_unary,
      repeat(choice(
        seq('?', $._return_expression, ':', $._return_expression),
        seq(choice('||', '&&', '==', '!=', '<', '<=', '>', '>=', '+', '-', '*', '/', '%'), $._return_unary),
      )),
    )),
    _return_unary: $ => choice(
      prec(8, seq(choice('-', '!'), $._return_unary)),
      prec(8, seq('try', $._return_unary)),
      $._return_postfix,
    ),
    _return_postfix: $ => seq(
      $._return_primary,
      repeat(choice(
        seq('.', field('property', $.identifier)),
        seq('::', field('name', $.identifier)),
        seq(
          '[',
          optional($._nl),
          $._return_expression,
          optional(seq(
            optional($._nl),
            choice('..', '...'),
            optional($._nl),
            $._return_expression,
          )),
          optional($._nl),
          ']',
        ),
        $.argument_list,
      )),
    ),
    _return_primary: $ => choice(
      $.integer,
      $.float,
      $.string,
      $.symbol,
      $.boolean,
      $.none_literal,
      'self',
      $.field_access,
      $.identifier,
      $.parenthesized_expression,
      $.array_literal,
      $.hash_literal,
      $.percent_symbol_array,
      $.percent_string_array,
    ),

    ternary_expression: $ => prec.right(1, seq(
      field('condition', $.expression),
      '?',
      field('then', $.expression),
      ':',
      field('else', $.expression),
    )),

    binary_expression: $ => choice(
      ...[
        ['||', 2],
        ['&&', 3],
        ['==', 4], ['!=', 4],
        ['<', 5], ['<=', 5], ['>', 5], ['>=', 5],
        ['+', 6], ['-', 6],
        ['*', 7], ['/', 7], ['%', 7],
      ].map(([op, p]) => prec.left(p, seq(
        field('left', $.expression),
        op,
        field('right', $.expression),
      ))),
    ),

    unary_expression: $ => prec(8, seq(
      choice('-', '!'),
      field('operand', $.expression),
    )),
    try_expression: $ => prec(8, seq('try', field('operand', $.expression))),
    raise_expression: $ => prec.right(8, seq(
      'raise',
      optional(choice(
        $.argument_list,
        seq($.expression, repeat(seq(',', $.expression))),
      )),
    )),
    yield_expression: $ => prec.right(8, seq(
      'yield',
      optional(choice(
        $.argument_list,
        seq($.expression, repeat(seq(',', $.expression))),
      )),
    )),

    postfix_expression: $ => choice(
      $.primary_expression,
      $.member_expression,
      $.namespace_expression,
      $.index_expression,
      $.call_expression,
      $.block_call_expression,
    ),

    call_expression: $ => prec.right(20, seq(
      field('function', choice(
        $.identifier,
        $.member_expression,
        $.namespace_expression,
      )),
      $.argument_list,
    )),
    argument_list: $ => seq(
      '(',
      optional($._nl),
      optional(seq($._argument, repeat(seq(',', optional($._nl), $._argument)))),
      optional($._nl),
      ')',
    ),
    _argument: $ => choice($.keyword_argument, $.expression),
    keyword_argument: $ => seq(
      field('name', $.identifier),
      ':',
      field('value', $.expression),
    ),

    member_expression: $ => prec(10, seq(
      field('object', $.expression),
      '.',
      field('property', $.identifier),
    )),

    namespace_expression: $ => prec(10, seq(
      field('object', choice($.identifier, $.namespace_expression)),
      '::',
      field('name', $.identifier),
    )),

    index_expression: $ => prec(10, seq(
      field('object', $.expression),
      '[',
      optional($._nl),
      field('index', $.expression),
      optional(seq(
        optional($._nl),
        choice('..', '...'),
        optional($._nl),
        field('end', $.expression),
      )),
      optional($._nl),
      ']',
    )),

    block_do: $ => seq(
      'do',
      optional($.block_parameter),
      statements($),
      'end',
    ),

    block_call_expression: $ => prec.right(1, seq(
      field('callee', choice(
        $.call_expression,
        $.member_expression,
        $.namespace_expression,
        $.identifier,
      )),
      $.block_do,
    )),

    block_parameter: $ => seq(
      '|',
      optional(commaSep1($.identifier)),
      '|',
    ),

    primary_expression: $ => choice(
      $.integer,
      $.float,
      $.string,
      $.symbol,
      $.boolean,
      $.none_literal,
      'self',
      $.field_access,
      $.identifier,
      $.parenthesized_expression,
      $.if_expression,
      $.unless_expression,
      $.case_expression,
      $.array_literal,
      $.hash_literal,
      $.percent_symbol_array,
      $.percent_string_array,
    ),

    percent_symbol_array: $ => seq(
      $.percent_symbol_open,
      optional($._nl),
      repeat(seq($.identifier, optional(choice(',', $._nl)))),
      optional($._nl),
      ']',
    ),
    percent_string_array: $ => seq(
      $.percent_string_open,
      optional($._nl),
      repeat(seq($.identifier, optional(choice(',', $._nl)))),
      optional($._nl),
      ']',
    ),
    percent_symbol_open: $ => token('%i['),
    percent_string_open: $ => token('%w['),

    array_literal: $ => seq(
      '[',
      optional($._nl),
      optional(seq($.expression, repeat(seq(',', optional($._nl), $.expression)))),
      optional($._nl),
      ']',
    ),
    hash_literal: $ => seq(
      '{',
      optional($._nl),
      optional(seq($.hash_pair, repeat(seq(',', optional($._nl), $.hash_pair)))),
      optional($._nl),
      '}',
    ),
    hash_pair: $ => seq(
      field('key', $.expression),
      '=>',
      field('value', $.expression),
    ),

    parenthesized_expression: $ => prec(11, seq(
      '(',
      optional($._nl),
      $.expression,
      optional($._nl),
      ')',
    )),
    field_access: $ => prec(11, seq('@', field('name', $.identifier))),
    none_literal: $ => 'None',

    if_expression: $ => prec.right(1, seq(
      'if',
      $.expression,
      statements($),
      repeat(seq(
        'elsif',
        $.expression,
        statements($),
      )),
      optional(seq(
        'else',
        statements($),
      )),
      'end',
    )),
    unless_expression: $ => prec.right(1, seq(
      'unless',
      $.expression,
      statements($),
      optional(seq(
        'else',
        statements($),
      )),
      'end',
    )),
    case_expression: $ => prec.right(1, seq(
      'case',
      optional($.expression),
      optional($._nl),
      repeat($.when_clause),
      optional(seq(
        'else',
        statements($),
      )),
      'end',
    )),

    integer: $ => /[0-9][0-9_]*/,
    float: $ => /[0-9][0-9_]*\.[0-9][0-9_]*/,
    boolean: $ => choice('true', 'false'),
    string: $ => choice(/"([^"\\]|\\.)*"/, /'([^'\\]|\\.)*'/),
    symbol: $ => token(seq(':', /[A-Za-z_][A-Za-z0-9_]*\??/)),
  },
});
