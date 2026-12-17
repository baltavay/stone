module.exports = grammar({
  name: 'tash',

  extras: $ => [/\s/, $.comment],

  word: $ => $.identifier,

  conflicts: $ => [
    [$.return_stmt],
    [$.type],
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
      repeat(choice(
        $.module_def,
        $.function_def,
        $.alias_decl,
        $.field_decl,
        $.include_stmt,
        $.extend_stmt,
        $._statement,
      )),
      'end',
    ),

    include_stmt: $ => seq('include', commaSep1($.qualified_name)),
    extend_stmt: $ => seq('extend', commaSep1($.qualified_name)),
    field_decl: $ => seq(field('name', $.identifier), ':', $.type),

    function_def: $ => seq(
      'def',
      optional(seq('self', '.')),
      field('name', $.identifier),
      optional($.parameter_list),
      optional(seq(':', $.type)),
      optional($.generic_clause),
      repeat($._statement),
      'end',
    ),

    parameter_list: $ => seq('(', optional(seq($.parameter, repeat(seq(',', $.parameter)))), ')'),
    parameter: $ => seq(optional('@'), field('name', $.identifier), ':', $.type),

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
      $.iterate_stmt,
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
    begin_stmt: $ => seq('begin', repeat($._statement), 'end', choice('while', 'until'), $.expression),
    iterate_stmt: $ => seq(
      $.expression,
      '.',
      field('method', $.identifier),
      optional($.argument_list),
      'do',
      optional($.block_parameter),
      repeat($._statement),
      'end',
    ),
    block_parameter: $ => seq('|', optional($.identifier), '|'),
    when_clause: $ => seq('when', commaSep1($.expression), repeat($._statement)),
    return_stmt: $ => seq('return', optional($.expression)),
    break_stmt: $ => 'break',
    continue_stmt: $ => choice('continue', 'next'),
    redo_stmt: $ => 'redo',
    puts_stmt: $ => seq('puts', $.expression),

    assignment: $ => seq(
      field('left', choice($.identifier, $.member_expression)),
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
      $.namespace_expression,
      $.member_expression,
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

    call_expression: $ => prec(9, seq(
      field('function', choice($.identifier, $.member_expression, $.namespace_expression)),
      $.argument_list,
    )),
    argument_list: $ => seq('(', optional(seq($.expression, repeat(seq(',', $.expression)))), ')'),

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

    primary_expression: $ => choice(
      $.integer,
      $.float,
      $.string,
      $.boolean,
      'self',
      $.identifier,
      $.parenthesized_expression,
      $.if_expression,
      $.unless_expression,
      $.case_expression,
      $.none_literal,
    ),

    parenthesized_expression: $ => prec(11, seq('(', $.expression, ')')),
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
