/**
 * @file Svelte grammar for tree-sitter
 * @author Amaan Qureshi <amaanq12@gmail.com>
 * @license MIT
 * @see {@link https://svelte.dev|Official website}
 */

/// <reference types="tree-sitter-cli/dsl" />
// @ts-check

const HTML = require("./grammar/html");

module.exports = grammar(HTML, {
  name: "svelte",

  conflicts: ($) => [[$.else_if_block], [$.else_block], [$.then_block], [$.catch_block]],

  externals: ($, original) =>
    original.concat([
      $.svelte_raw_text,
      $.svelte_raw_text_each,
      $.svelte_raw_text_snippet_arguments,
      "@",
      "#",
      "/",
      ":",
      $._value_glue,
    ]),

  supertypes: ($) => [$._node],

  rules: {
    _node: ($, original) =>
      choice(
        original,

        $.if_statement,
        $.each_statement,
        $.await_statement,
        $.key_statement,
        $.snippet_statement,

        $.expression,

        $.html_tag,
        $.const_tag,
        $.debug_tag,
        $.render_tag,
      ),

    // `<title>` may hold elements to the parser, so only `<textarea>` is text.
    element: ($) =>
      choice(
        seq($.start_tag, repeat($._node), choice($.end_tag, $._implicit_end_tag)),
        seq(alias($.rcdata_start_tag, $.start_tag), repeat($._textarea_node), $.end_tag),
        $.self_closing_tag,
      ),

    // Text, character references and `{…}`. Blocks and tags are accepted too.
    _textarea_node: ($) =>
      choice(
        alias($._rcdata_text, $.text),
        $.entity,
        $.expression,
        $.if_statement,
        $.each_statement,
        $.await_statement,
        $.key_statement,
        $.snippet_statement,
        $.html_tag,
        $.const_tag,
        $.debug_tag,
        $.render_tag,
      ),

    rcdata_start_tag: ($) => seq("<", alias($._rcdata_start_tag_name, $.tag_name), repeat($._attribute), ">"),

    start_tag: ($) => seq("<", alias($._start_tag_name, $.tag_name), repeat($._attribute), ">"),

    script_start_tag: ($) => seq("<", alias($._script_start_tag_name, $.tag_name), repeat($._attribute), ">"),

    style_start_tag: ($) => seq("<", alias($._style_start_tag_name, $.tag_name), repeat($._attribute), ">"),

    // `<script />` and `<style />` are closed by their `/>`, which HTML does not allow.
    self_closing_tag: ($) =>
      seq(
        "<",
        alias(
          choice($._start_tag_name, $._rcdata_start_tag_name, $._script_start_tag_name, $._style_start_tag_name),
          $.tag_name,
        ),
        repeat($._attribute),
        "/>",
      ),

    // A tag may hold JavaScript comments between its attributes.
    _attribute: ($) => choice($.attribute, alias($._tag_comment, $.comment)),

    _tag_comment: (_) => token(choice(seq("//", /[^\r\n]*/), seq("/*", /[^*]*\*+([^/*][^*]*\*+)*/, "/"))),

    _single_quoted_attribute_value: ($) =>
      repeat1(
        choice(
          // Either any random non-expression piece of string…
          /[^{']+/,
          // …or an expression.
          $.expression,
        ),
      ),

    _double_quoted_attribute_value: ($) =>
      repeat1(
        choice(
          // Either any random non-expression piece of string…
          /[^{"]+/,
          // …or an expression.
          $.expression,
        ),
      ),

    // Svelte interpolations can occur anywhere inside quoted HTML attributes,
    // so we've got to modify `quoted_attribute_value`.
    quoted_attribute_value: ($) =>
      choice(
        seq("'", optional(alias($._single_quoted_attribute_value, $.attribute_value)), "'"),
        seq('"', optional(alias($._double_quoted_attribute_value, $.attribute_value)), '"'),
      ),

    // Also, an expression counts as a third type of possible attribute value
    // alongside quoted and unquoted.
    attribute: ($) =>
      seq(
        choice(
          seq($.attribute_name, optional(seq("=", choice($.quoted_attribute_value, $._unquoted_value)))),
          alias($.expression, $.attribute_name),
          $.attach_tag,
        ),
      ),

    // Text and expressions that touch make one unquoted value, as in `href=/posts/{id}`.
    _unquoted_value: ($) =>
      prec.right(
        seq(
          choice($.attribute_value, $.expression),
          repeat(seq($._value_glue, choice($.expression, alias($._glued_value, $.attribute_value)))),
        ),
      ),

    if_statement: ($) => seq($.if_start, repeat($._node), repeat($.else_if_block), optional($.else_block), $.if_end),

    _if_start_tag: (_) => tag("#", "if"),
    if_start: ($) => seq("{", alias($._if_start_tag, $.block_start_tag), field("condition", $.svelte_raw_text), "}"),

    _else_if_tag: (_) => tag(":", "else", "if"),
    else_if_start: ($) => seq("{", alias($._else_if_tag, $.block_tag), field("condition", $.svelte_raw_text), "}"),

    else_if_block: ($) => seq($.else_if_start, repeat($._node)),

    _else_tag: (_) => tag(":", "else"),
    else_start: ($) => seq("{", alias($._else_tag, $.block_tag), "}"),
    else_block: ($) => seq($.else_start, repeat($._node)),

    _if_end_tag: (_) => tag("/", "if"),
    if_end: ($) => seq("{", alias($._if_end_tag, $.block_end_tag), "}"),

    each_statement: ($) => seq($.each_start, repeat($._node), optional(seq($.else_block, repeat($._node))), $.each_end),

    _each_start_tag: (_) => tag("#", "each"),
    each_start: ($) =>
      seq(
        "{",
        alias($._each_start_tag, $.block_start_tag),
        choice(
          field("identifier", $.svelte_raw_text),
          seq(
            field("identifier", alias($.svelte_raw_text_each, $.svelte_raw_text)),
            "as",
            field("parameter", $.svelte_raw_text),
          ),
        ),
        "}",
      ),

    _each_end_tag: (_) => tag("/", "each"),
    each_end: ($) => seq("{", alias($._each_end_tag, $.block_end_tag), "}"),

    await_statement: ($) =>
      seq($.await_start, repeat($._node), optional($.then_block), optional($.catch_block), $.await_end),

    _await_start_tag: (_) => tag("#", "await"),
    await_start: ($) => seq("{", alias($._await_start_tag, $.block_start_tag), $.svelte_raw_text, "}"),

    _then_tag: (_) => tag(":", "then"),
    then_start: ($) => seq("{", alias($._then_tag, $.block_tag), optional($.svelte_raw_text), "}"),
    then_block: ($) => seq($.then_start, repeat($._node)),

    _catch_tag: (_) => tag(":", "catch"),
    catch_start: ($) => seq("{", alias($._catch_tag, $.block_tag), optional($.svelte_raw_text), "}"),
    catch_block: ($) => seq($.catch_start, repeat($._node)),

    _await_end_tag: (_) => tag("/", "await"),
    await_end: ($) => seq("{", alias($._await_end_tag, $.block_end_tag), "}"),

    key_statement: ($) => seq($.key_start, repeat($._node), $.key_end),

    _key_start_tag: (_) => tag("#", "key"),
    key_start: ($) => seq("{", alias($._key_start_tag, $.block_start_tag), $.svelte_raw_text, "}"),

    _key_end_tag: (_) => tag("/", "key"),
    key_end: ($) => seq("{", alias($._key_end_tag, $.block_end_tag), "}"),

    snippet_statement: ($) => seq($.snippet_start, repeat($._node), $.snippet_end),

    _snippet_start_tag: (_) => tag("#", "snippet"),
    snippet_start: ($) =>
      seq(
        "{",
        alias($._snippet_start_tag, $.block_start_tag),
        alias(/[a-zA-Z$_][a-zA-Z0-9_]*/, $.snippet_name),
        optional(alias($._type_parameters, $.snippet_type_parameters)),
        "(",
        optional(alias($.svelte_raw_text_snippet_arguments, $.svelte_raw_text)),
        ")",
        "}",
      ),

    // TypeScript generics, as in `{#snippet row<T extends () => void>(item: T)}`. A `<` or `>` inside a string or a
    // comment does not nest.
    _type_parameters: ($) =>
      seq("<", repeat(choice(/[^<>="'`/]+/, "/", "=>", "=", $._type_string, $._tag_comment, $._type_parameters)), ">"),

    _type_string: (_) => token(choice(/'([^'\\\n]|\\.)*'/, /"([^"\\\n]|\\.)*"/, /`([^`\\]|\\[\s\S])*`/)),

    _snippet_end_tag: (_) => tag("/", "snippet"),
    snippet_end: ($) => seq("{", alias($._snippet_end_tag, $.block_end_tag), "}"),

    expression: ($) => seq("{", $.svelte_raw_text, "}"),

    _tag_value: ($) => seq(token.immediate(/\s+/), $.svelte_raw_text),

    _html_tag: (_) => tag("@", "html"),
    html_tag: ($) => seq("{", alias($._html_tag, $.expression_tag), $._tag_value, "}"),

    _const_tag: (_) => tag("@", "const"),
    const_tag: ($) => seq("{", alias($._const_tag, $.expression_tag), $._tag_value, "}"),

    _debug_tag: (_) => tag("@", "debug"),
    // `{@debug}` alone stops on any change of state.
    debug_tag: ($) => seq("{", alias($._debug_tag, $.expression_tag), optional($._tag_value), "}"),

    _render_tag: (_) => tag("@", "render"),
    render_tag: ($) => seq("{", alias($._render_tag, $.expression_tag), $._tag_value, "}"),

    _attach_tag: (_) => tag("@", "attach"),
    attach_tag: ($) => seq("{", alias($._attach_tag, $.expression_tag), $._tag_value, "}"),

    attribute_name: (_) => /[^<>{}"'/=\s]+/,

    _glued_value: (_) => /[^<>{}"'=\s][^>{}\s]*/,

    // An unquoted value runs to whitespace, `>` or a brace.
    attribute_value: (_) => /[^<>{}"'=\s][^>{}\s]*/,

    // Text keeps the whitespace around it, as in HTML; an `&` that cannot start a character reference is text. So is
    // a `}` outside an expression.
    // A `<?` that opens no processing instruction is text too: as an error, each one costs more than the last.
    // The leading whitespace is a token of its own, as in HTML, so that a `<` after whitespace starts there.
    text: ($) =>
      prec.right(
        1,
        choice(
          seq(
            optional($._space),
            token(/([^<{&\s]|&([^A-Za-z#<{&]|#[^0-9xX<{&]))([^<{&]|&([^A-Za-z#<{&]|#[^0-9xX<{&]))*/),
          ),
          seq(optional($._space), choice("&", "<?")),
        ),
      ),
  },
});

/**
 * @param  {string} sym
 * @param  {string} text
 * @rest param {string} ...other
 * @return {SeqRule}
 */
function tag(sym, text, ...other) {
  return seq(sym, field("tag", token.immediate(text)), ...other.map((rule) => field("tag", rule)));
}
