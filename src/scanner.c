#define HTML_CASE_SENSITIVE_TAGS
#define HTML_CUSTOM_START_TAG
#define HTML_NO_ENTRY_POINTS
#include "html/scanner.c"

enum {
    SVELTE_RAW_TEXT = HTML_TOKEN_COUNT,
    SVELTE_RAW_TEXT_EACH,
    SVELTE_RAW_TEXT_SNIPPET_ARGUMENTS,
    AT,
    HASH,
    SLASH,
    COLON,
    VALUE_GLUE,
};

static inline bool is_identifier_char(int32_t c) { return iswalnum(c) || c == '_' || c == '$'; }

// The code read so far, as far as it decides whether a `/` divides or opens a regular expression.
typedef struct {
    int32_t last;       // the last character that is neither whitespace nor part of a comment, 0 at the start
    int32_t before;     // the character right in front of it, whitespace included
    int32_t previous;   // the character just read
    char word[8];       // the identifier that ends at `last`
    unsigned length;
} Code;

static void code_read(Code *code, int32_t c) {
    if (!iswspace(c)) {
        if (is_identifier_char(c)) {
            if (!is_identifier_char(code->previous)) {
                code->length = 0;
            }
            if (code->length < sizeof(code->word)) {
                code->word[code->length] = c < 0x80 ? (char)c : '?';
            }
            code->length++;
        }
        code->before = code->previous;
        code->last = c;
    }
    code->previous = c;
}

static bool regex_may_start(const Code *code) {
    static const char *const KEYWORDS[] = {"await", "case",   "delete", "in",    "new",  "of",
                                           "return", "throw", "typeof", "void", "yield"};
    int32_t c = code->last;
    if (c == 0) {
        return true;
    }
    if (is_identifier_char(c)) {
        for (unsigned i = 0; i < sizeof(KEYWORDS) / sizeof(*KEYWORDS); i++) {
            if (strlen(KEYWORDS[i]) == code->length && strncmp(KEYWORDS[i], code->word, code->length) == 0) {
                return true;
            }
        }
        return false;
    }
    if ((c == '+' || c == '-') && code->before == c) {
        return false;
    }
    // `a! / 2` asserts in TypeScript; `!/x/` negates.
    if (c == '!' && (is_identifier_char(code->before) || code->before == ')' || code->before == ']')) {
        return false;
    }
    return c < 0x80 && strchr("(,=:[?;{&|+-*%^~!<>", (int)c) != NULL;
}

// Consumes a regular expression after its opening slash. It cannot span lines.
static void scan_javascript_regex(TSLexer *lexer) {
    bool in_class = false;
    while (!lexer->eof(lexer) && lexer->lookahead != '\n' && lexer->lookahead != '\r') {
        int32_t c = lexer->lookahead;
        advance(lexer);
        if (c == '\\') {
            if (lexer->lookahead != '\n' && lexer->lookahead != '\r') {
                advance(lexer);
            }
        } else if (c == '[') {
            in_class = true;
        } else if (c == ']') {
            in_class = false;
        } else if (c == '/' && !in_class) {
            return;
        }
    }
}

// Consumes a block comment from its `*`.
static void scan_javascript_block_comment(TSLexer *lexer) {
    advance(lexer);
    while (!lexer->eof(lexer)) {
        bool star = lexer->lookahead == '*';
        advance(lexer);
        if (star && lexer->lookahead == '/') {
            advance(lexer);
            return;
        }
    }
}

// Consumes what a `/`, already read, starts: a comment, a regular expression or nothing more.
static void scan_javascript_slash(TSLexer *lexer, Code *code) {
    if (lexer->lookahead == '*') {
        scan_javascript_block_comment(lexer);
    } else if (lexer->lookahead == '/') {
        while (!lexer->eof(lexer) && lexer->lookahead != '\n' && lexer->lookahead != '\r') {
            advance(lexer);
        }
    } else if (regex_may_start(code)) {
        scan_javascript_regex(lexer);
        code_read(code, ')'); // a `/` after it divides
    } else {
        code_read(code, '/');
    }
}

// Consumes a quoted string from its opening quote. It ends at the line's end if it is not closed.
static void scan_javascript_quoted_string(TSLexer *lexer) {
    int32_t delimiter = lexer->lookahead;
    advance(lexer);
    while (!lexer->eof(lexer) && lexer->lookahead != '\n' && lexer->lookahead != '\r') {
        int32_t c = lexer->lookahead;
        advance(lexer);
        if (c == '\\') {
            advance(lexer);
        } else if (c == delimiter) {
            return;
        }
    }
}

// Consumes a template string from its opening backtick. Templates nest to any depth, so the open `${` are kept on
// the heap: recursing overflowed the stack of the host process.
static void scan_javascript_template_string(TSLexer *lexer) {
    advance(lexer);

    // One entry per open `${`: the number of braces open inside it.
    Array(uint32_t) braces = array_new();
    bool in_template = true;
    Code code = {0};
    while (!lexer->eof(lexer)) {
        int32_t c = lexer->lookahead;
        if (in_template) {
            advance(lexer);
            if (c == '\\') {
                advance(lexer);
            } else if (c == '`') {
                in_template = false;
                code_read(&code, ')');
                if (braces.size == 0) {
                    break;
                }
            } else if (c == '$' && lexer->lookahead == '{') {
                advance(lexer);
                array_push(&braces, 0);
                in_template = false;
                code = (Code){0};
            }
        } else if (c == '\'' || c == '"') {
            scan_javascript_quoted_string(lexer);
            code_read(&code, ')');
        } else if (c == '/') {
            advance(lexer);
            scan_javascript_slash(lexer, &code);
        } else {
            advance(lexer);
            if (c == '`') {
                in_template = true;
                continue;
            }
            if (c == '{') {
                (*array_back(&braces))++;
            } else if (c == '}') {
                if (*array_back(&braces) == 0) {
                    braces.size--;
                    in_template = true;
                    continue;
                }
                (*array_back(&braces))--;
            }
            code_read(&code, c);
        }
    }
    array_delete(&braces);
}

// Whether `/`, already read, is followed by the rest of a `{/name}` block end; any other `{/` opens a regular
// expression.
static bool is_block_end(TSLexer *lexer, Code *code) {
    static const char *const BLOCKS[] = {"await", "each", "if", "key", "snippet"};
    while (is_identifier_char(lexer->lookahead)) {
        code_read(code, lexer->lookahead);
        advance(lexer);
    }
    while (iswspace(lexer->lookahead)) {
        advance(lexer);
    }
    if (lexer->lookahead != '}') {
        return false;
    }
    for (unsigned i = 0; i < sizeof(BLOCKS) / sizeof(*BLOCKS); i++) {
        if (strlen(BLOCKS[i]) == code->length && strncmp(BLOCKS[i], code->word, code->length) == 0) {
            return true;
        }
    }
    return false;
}

// JavaScript up to what ends it: the `}` of an expression, the `)` of a snippet's parameters, or the `as` of an
// `{#each}`. Braces, brackets, strings, comments and regular expressions are read so that none inside them ends it.
// Text left open runs to the end of the file and the closer is reported missing: failing would rescan the rest of the
// file from every `{`.
static bool scan_javascript(TSLexer *lexer, TSSymbol symbol) {
    Code code = {0};
    bool advanced_once = false;
    uint32_t braces = 0;
    uint32_t brackets = 0;

    while (iswspace(lexer->lookahead)) {
        skip(lexer);
    }
    // `{@html`, `{#if` and `{:else}` are not expressions.
    if (lexer->lookahead == '@' || lexer->lookahead == '#' || lexer->lookahead == ':') {
        return false;
    }
    // `{/if}` closes a block; any other `/` here starts a comment or a regular expression.
    if (lexer->lookahead == '/') {
        advance(lexer);
        advanced_once = true;
        if (lexer->lookahead == '*' || lexer->lookahead == '/') {
            scan_javascript_slash(lexer, &code);
        } else if (is_block_end(lexer, &code)) {
            // With no such block open this is an error, not an expression.
            return false;
        } else {
            scan_javascript_regex(lexer);
            code_read(&code, ')');
        }
    }

    lexer->result_symbol = symbol;
    while (!lexer->eof(lexer)) {
        int32_t c = lexer->lookahead;
        if (symbol == SVELTE_RAW_TEXT_SNIPPET_ARGUMENTS ? c == ')' && brackets == 0 : c == '}' && braces == 0) {
            lexer->mark_end(lexer);
            // `{#each items, i}` has no `as`: its whole head is one expression.
            if (symbol == SVELTE_RAW_TEXT_EACH) {
                lexer->result_symbol = SVELTE_RAW_TEXT;
            }
            return advanced_once;
        }

        // The `as` of `{#each items as item}`, not the one in `ideas` or in `(x as Item[])`.
        if (symbol == SVELTE_RAW_TEXT_EACH && c == 'a' && braces == 0 && brackets == 0 && advanced_once &&
            (iswspace(code.previous) || code.previous == ')' || code.previous == ']' || code.previous == '}')) {
            lexer->mark_end(lexer);
            advance(lexer);
            code_read(&code, 'a');
            if (lexer->lookahead == 's') {
                advance(lexer);
                code_read(&code, 's');
                if (iswspace(lexer->lookahead) || lexer->lookahead == '{' || lexer->lookahead == '[') {
                    return true;
                }
            }
            continue;
        }

        advanced_once = true;
        switch (c) {
            case '/':
                advance(lexer);
                scan_javascript_slash(lexer, &code);
                continue;
            case '"':
            case '\'':
                scan_javascript_quoted_string(lexer);
                code_read(&code, ')');
                continue;
            case '`':
                scan_javascript_template_string(lexer);
                code_read(&code, ')');
                continue;
            case '\\':
                advance(lexer);
                break;
            case '{':
                braces++;
                break;
            case '}':
                braces -= braces > 0;
                break;
            case '(':
            case '[':
                brackets++;
                break;
            case ')':
            case ']':
                brackets -= brackets > 0;
                break;
            default:
                break;
        }
        advance(lexer);
        code_read(&code, c);
    }

    lexer->mark_end(lexer);
    return advanced_once;
}

// Whether `{`, the lookahead, goes on with or closes a block: `{:else}`, `{/if}`.
static bool scan_block_delimiter(TSLexer *lexer) {
    advance(lexer);
    while (iswspace(lexer->lookahead)) {
        advance(lexer);
    }
    if (lexer->lookahead == ':') {
        return true;
    }
    if (lexer->lookahead != '/') {
        return false;
    }
    advance(lexer);
    Code code = {0};
    return is_block_end(lexer, &code);
}

// Consumes `textarea` and reports whether the tag name ends right after it.
static bool scan_textarea_name(TSLexer *lexer) {
    for (const char *c = "textarea"; *c; c++) {
        if (lexer->lookahead != *c) {
            return false;
        }
        advance(lexer);
    }
    return lexer->eof(lexer) || iswspace(lexer->lookahead) || lexer->lookahead == '/' || lexer->lookahead == '>';
}

// Whether `</textarea` follows before another `<textarea`. Without it the element is read as markup, which lets an
// ancestor's end tag close it; stopping at the next one keeps many unclosed ones from taking quadratic time.
static bool has_textarea_end(TSLexer *lexer) {
    while (!lexer->eof(lexer)) {
        if (lexer->lookahead != '<') {
            advance(lexer);
            continue;
        }
        advance(lexer);
        bool closing = lexer->lookahead == '/';
        if (closing) {
            advance(lexer);
        }
        if (scan_textarea_name(lexer)) {
            return closing;
        }
    }
    return false;
}

// Svelte reads the content of a `<textarea>` as text and `{…}`, where a `<` starts no element.
static TSSymbol html_start_tag_symbol(const Tag *tag, TSLexer *lexer, const bool *valid_symbols) {
    switch (tag->type) {
        case SCRIPT:
            return SCRIPT_START_TAG_NAME;
        case STYLE:
            return STYLE_START_TAG_NAME;
        case TEXTAREA:
            return valid_symbols[RCDATA_START_TAG_NAME] && has_textarea_end(lexer) ? RCDATA_START_TAG_NAME
                                                                                    : START_TAG_NAME;
        default:
            return START_TAG_NAME;
    }
}

// One run of text in a `<textarea>`, up to `{`, a character reference or the end tag.
static bool scan_textarea_text(TSLexer *lexer) {
    bool has_text = false;

    lexer->result_symbol = RCDATA_TEXT;
    while (!lexer->eof(lexer) && lexer->lookahead != '{') {
        if (lexer->lookahead == '<') {
            lexer->mark_end(lexer);
            advance(lexer);
            if (lexer->lookahead == '/') {
                advance(lexer);
                if (scan_textarea_name(lexer)) {
                    return has_text;
                }
            }
            has_text = true;
        } else if (lexer->lookahead == '&') {
            lexer->mark_end(lexer);
            advance(lexer);
            if (iswalpha(lexer->lookahead)) {
                return has_text;
            }
            if (lexer->lookahead == '#') {
                advance(lexer);
                if (iswdigit(lexer->lookahead)) {
                    return has_text;
                }
                if (lexer->lookahead == 'x' || lexer->lookahead == 'X') {
                    advance(lexer);
                    if (iswxdigit(lexer->lookahead)) {
                        return has_text;
                    }
                }
            }
            has_text = true;
        } else {
            has_text = has_text || !iswspace(lexer->lookahead);
            advance(lexer);
        }
    }

    lexer->mark_end(lexer);
    return has_text;
}

static bool scan_svelte(Scanner *scanner, TSLexer *lexer, const bool *valid_symbols) {
    // In error recovery every token is valid. An expression tried at each position would read to the end of the file.
    bool is_error_recovery = valid_symbols[START_TAG_NAME] && valid_symbols[RAW_TEXT];
    bool in_raw_text = valid_symbols[RAW_TEXT] && !valid_symbols[START_TAG_NAME] && !valid_symbols[END_TAG_NAME];
    if (!is_error_recovery && !in_raw_text) {
        if (valid_symbols[SVELTE_RAW_TEXT_SNIPPET_ARGUMENTS]) {
            return scan_javascript(lexer, SVELTE_RAW_TEXT_SNIPPET_ARGUMENTS);
        }
        if (valid_symbols[SVELTE_RAW_TEXT_EACH]) {
            return scan_javascript(lexer, SVELTE_RAW_TEXT_EACH);
        }
        if (valid_symbols[SVELTE_RAW_TEXT]) {
            return scan_javascript(lexer, SVELTE_RAW_TEXT);
        }
    }
    if (!is_error_recovery && valid_symbols[RCDATA_TEXT] && !valid_symbols[START_TAG_NAME]) {
        return scan_textarea_text(lexer);
    }
    // Empty, where an unquoted value goes on with no whitespace.
    if (!is_error_recovery && valid_symbols[VALUE_GLUE]) {
        int32_t c = lexer->lookahead;
        if (c == '/') {
            lexer->mark_end(lexer);
            advance(lexer);
            if (lexer->lookahead != '>') {
                lexer->result_symbol = VALUE_GLUE;
                return true;
            }
            advance(lexer);
            lexer->mark_end(lexer);
            if (scanner->tags.size > 0) {
                pop_tag(scanner);
            }
            lexer->result_symbol = SELF_CLOSING_TAG_DELIMITER;
            return true;
        }
        if (!lexer->eof(lexer) && !iswspace(c) && c != '>' && c != '<' && c != '"' && c != '\'' && c != '=' &&
            c != '}') {
            lexer->mark_end(lexer);
            lexer->result_symbol = VALUE_GLUE;
            return true;
        }
    }
    // An element opened inside a block ends with it, where HTML lets its end tag be left out.
    if (!is_error_recovery && !in_raw_text && valid_symbols[IMPLICIT_END_TAG] && scanner->tags.size > 0 &&
        tag_has_optional_end(array_back(&scanner->tags))) {
        while (iswspace(lexer->lookahead)) {
            skip(lexer);
        }
        if (lexer->lookahead == '{') {
            lexer->mark_end(lexer);
            if (!scan_block_delimiter(lexer)) {
                return false;
            }
            pop_tag(scanner);
            lexer->result_symbol = IMPLICIT_END_TAG;
            return true;
        }
    }
    return scan(scanner, lexer, valid_symbols);
}

void *tree_sitter_svelte_external_scanner_create() { return ts_calloc(1, sizeof(Scanner)); }

bool tree_sitter_svelte_external_scanner_scan(void *payload, TSLexer *lexer, const bool *valid_symbols) {
    return scan_svelte((Scanner *)payload, lexer, valid_symbols);
}

unsigned tree_sitter_svelte_external_scanner_serialize(void *payload, char *buffer) {
    return serialize((Scanner *)payload, buffer);
}

void tree_sitter_svelte_external_scanner_deserialize(void *payload, const char *buffer, unsigned length) {
    deserialize((Scanner *)payload, buffer, length);
}

void tree_sitter_svelte_external_scanner_destroy(void *payload) { destroy((Scanner *)payload); }
