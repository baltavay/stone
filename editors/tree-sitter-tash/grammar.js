module.exports = grammar({
  name: 'tash',

  extras: $ => [/\s/, $.comment],

  word: $ => $.identifier,

  conflicts: $ => [
    [$.return_stmt],
    [$.type],
    [$.begin_stmt],
    [$.function_def, $.visibility_stmt],
    [$.module_def, $.primary_expression],
    [$.field_decl, $.assignment],
    [$.abstract_method],
  ],

  rules: {
    source_file: $ => repeat($._top_level),

    _top_level: $ => choice(
      $.module_def,
      $.function_def,
      $.alias_decl,
      $.require_stmt,
      $._statement,
    ),

    comment: $ => token(prec(-1, /#.*/)),

    identifier: $ => /[A-Za-z_][A-Za-z0-9_]*[?!]?/,
    qualified_name: $ => field('name', seq($.identifier, repeat(seq('::', $.identifier)))),

    require_stmt: $ => seq('require', field('path', $.string)),

    // ---------------- modules ----------------
    module_def: $ => seq(
      'module',
      field('name', $.qualified_name),
      optional(seq('(', commaSep1($.identifier), ')')),
      repeat(choice(
        $.module_def,
        $.function_def,
        $.abstract_method,
        $.alias_decl,
        $.field_decl,
        $.include_stmt,
        $.extend_stmt,
        $.visibility_stmt,
        $._statement,
      )),
      'end',
    ),

    include_stmt: $ => seq('include', commaSep1($.type)),
    extend_stmt: $ => seq('extend', commaSep1($.type)),
    abstract_method: $ => seq(
      'abstract',
      'def',
      field('name', $.identifier),
      optional($.parameter_list),
      optional(seq(':', $.type)),
      optional($.generic_clause),
    ),
    field_decl: $ => seq(field('name', $.identifier), ':', $.type, optional(seq('=', $.expression))),

    function_def: $ => seq(
      optional(choice('private', 'public', 'protected')),
      'def',
      optional(seq('self', '.')),
      field('name', $.identifier),
      optional($.parameter_list),
      optional(seq(':', $.type)),
      optional($.generic_clause),
      repeat($._statement),
      'end',
    ),

    visibility_stmt: $ => choice('private', 'public', 'protected'),

    parameter_list: $ => seq('(', optional(seq($._parameter_or_star, repeat(seq(',', $._parameter_or_star)))), ')'),
    _parameter_or_star: $ => choice('*', $.parameter),
    parameter: $ => seq(optional('@'), field('name', $.identifier), ':', $.type, optional(seq('=', $.expression))),

    generic_clause: $ => seq(
      'forall',
      commaSep1($.identifier),
      optional(seq('where', commaSep1($.constraint))),
    ),
    constraint: $ => seq(field('tvar', $.identifier), 'includes', field('mixin', $.qualified_name)),

    alias_decl: $ => seq(
      'alias',
      field('name', $.qualified_name),
      '=',
      commaSep1($.type),
    ),

    type: $ => seq(
      $.qualified_name,
      optional(seq('(', commaSep1($.type), ')')),
    ),

    // ---------------- statements ----------------
    _statement: $ => choice(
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
      $.assignment,
      $.expression_statement,
    ),

    while_stmt: $ => seq('while', $.expression, optional('do'), repeat($._statement), 'end'),
    until_stmt: $ => seq('until', $.expression, optional('do'), repeat($._statement), 'end'),
    loop_stmt: $ => seq('loop', optional('do'), repeat($._statement), 'end'),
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
      repeat($._statement),
      'end',
    ),
    begin_stmt: $ => seq(
      'begin',
      repeat($._statement),
      optional(seq('rescue', optional(seq('=>', $.identifier)), repeat($._statement))),
      optional(seq('ensure', repeat($._statement))),
      'end',
      optional(seq(choice('while', 'until'), $.expression)),
    ),
    block_call_expression: $ => prec.right(1, seq(
      field('callee', choice($.call_expression, $.member_expression, $.namespace_expression, $.identifier)),
      'do',
      optional($.block_parameter),
      repeat($._statement),
      'end',
    )),
    block_parameter: $ => seq('|', optional(commaSep1($.identifier)), '|'),
    when_clause: $ => seq('when', commaSep1($.expression), repeat($._statement)),
    return_stmt: $ => seq('return', optional($.expression)),
    break_stmt: $ => 'break',
    continue_stmt: $ => choice('continue', 'next'),
    redo_stmt: $ => 'redo',
    puts_stmt: $ => seq('puts', $.expression),

    assignment: $ => seq(
      field('left', choice($.identifier, $.member_expression, $.index_expression, $.field_access)),
      optional(seq(':', $.type)),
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
      $.namespace_expression,
      $.member_expression,
      $.index_expression,
      $.block_call_expression,
      $.call_expression,
      $.primary_expression,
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

    unary_expression: $ => prec(8, seq(choice('-', '!'), field('operand', $.expression))),
    try_expression: $ => prec(8, seq('try', field('operand', $.expression))),
    raise_expression: $ => prec.right(8, seq('raise', optional($.expression))),
    yield_expression: $ => prec.right(8, seq('yield', optional(seq($.expression, repeat(seq(',', $.expression)))))),

    call_expression: $ => prec(9, seq(
      field('function', choice($.identifier, $.member_expression, $.namespace_expression)),
      $.argument_list,
    )),
    argument_list: $ => seq('(', optional(seq($._argument, repeat(seq(',', $._argument)))), ')'),
    _argument: $ => choice($.keyword_argument, $.expression),
    keyword_argument: $ => seq(field('name', $.identifier), ':', field('value', $.expression)),

    member_expression: $ => prec(10, seq(
      field('object', $.expression),
      '.',
      field('property', $.identifier),
    )),

    namespace_expression: $ => prec(10, seq(
      field('object', $.expression),
      '::',
      field('name', $.identifier),
    )),

    index_expression: $ => prec(10, seq(
      field('object', $.expression),
      '[',
      field('index', $.expression),
      optional(seq(choice('..', '...'), field('end', $.expression))),
      ']',
    )),

    primary_expression: $ => choice(
      $.integer,
      $.float,
      $.string,
      $.boolean,
      'self',
      $.field_access,
      $.identifier,
      $.parenthesized_expression,
      $.if_expression,
      $.unless_expression,
      $.case_expression,
      $.array_literal,
      $.hash_literal,
      $.none_literal,
    ),

    array_literal: $ => seq('[', optional(seq($.expression, repeat(seq(',', $.expression)))), ']'),
    hash_literal: $ => seq('{', optional(seq($.hash_pair, repeat(seq(',', $.hash_pair)))), '}'),
    hash_pair: $ => seq(field('key', $.expression), '=>', field('value', $.expression)),

    parenthesized_expression: $ => prec(11, seq('(', $.expression, ')')),
    field_access: $ => prec(11, seq('@', field('name', $.identifier))),
    none_literal: $ => 'None',
    if_expression: $ => seq(
      'if',
      $.expression,
      repeat($._statement),
      repeat(seq('elsif', $.expression, repeat($._statement))),
      optional(seq('else', repeat($._statement))),
      'end',
    ),
    unless_expression: $ => seq(
      'unless',
      $.expression,
      repeat($._statement),
      optional(seq('else', repeat($._statement))),
      'end',
    ),
    case_expression: $ => seq(
      'case',
      optional($.expression),
      repeat($.when_clause),
      optional(seq('else', repeat($._statement))),
      'end',
    ),

    integer: $ => /[0-9][0-9_]*/,
    float: $ => /[0-9][0-9_]*\.[0-9][0-9_]*/,
    boolean: $ => choice('true', 'false'),
    string: $ => /"([^"\\]|\\.)*"/,
  },
});

function commaSep1(rule) {
  return seq(rule, repeat(seq(',', rule)));
}
