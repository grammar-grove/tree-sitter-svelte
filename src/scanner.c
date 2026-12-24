#define HTML_CASE_SENSITIVE_TAGS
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
};

static bool scan_javascript_quoted_string(TSLexer *lexer, int32_t delimiter);

// After consuming a forward slash and seeing an asterisk immediately after it,
// call this function to advance the lexer to the end of the JavaScript block
// comment.
static bool scan_javascript_block_comment(TSLexer *lexer) {
    if (lexer->lookahead != '*') {
        return false;
    }
    advance(lexer);
    while (lexer->lookahead) {
        switch (lexer->lookahead) {
            case '*':
                advance(lexer);
                if (lexer->lookahead == '/') {
                    advance(lexer);
                    return true;
                }
                break;
            default:
                advance(lexer);
        }
    }
    return false;
}

// After consuming a forward slash and seeing another forward slash immediately
// after it, call this function to advance the lexer to the end of the
// JavaScript line comment.
static bool scan_javascript_line_comment(TSLexer *lexer) {
    if (lexer->lookahead != '/') {
        return false;
    }
    advance(lexer);
    while (lexer->lookahead) {
        switch (lexer->lookahead) {
            case '\n':
            case '\r':
                advance(lexer);
                return true;
            default:
                advance(lexer);
        }
    }
    return false;
}

// When you see a single or double quote that starts a string, call this
// function to scan through until the end of the quoted string.
static bool scan_javascript_quoted_string(TSLexer *lexer, int32_t delimiter) {
    if (lexer->lookahead != delimiter) {
        return false;
    }
    advance(lexer);
    while (lexer->lookahead) {
        switch (lexer->lookahead) {
            case '\\':
                // Escape character. Advance again.
                advance(lexer);
                advance(lexer);
                break;
            default:
                if (lexer->lookahead == delimiter) {
                    advance(lexer);
                    return true;
                }
                advance(lexer);
        }
    }
    return false;
}

// Consumes a template string from its opening backtick. Templates nest to any depth, so the open `${` are kept on
// the heap: recursing overflowed the stack of the host process.
static void scan_javascript_template_string(TSLexer *lexer) {
    if (lexer->lookahead != '`') {
        return;
    }
    advance(lexer);

    // One entry per open `${`: the number of braces open inside it.
    Array(uint32_t) braces = array_new();
    bool in_template = true;
    while (!lexer->eof(lexer)) {
        int32_t c = lexer->lookahead;
        if (c == '\\') {
            advance(lexer);
            advance(lexer);
        } else if (in_template) {
            advance(lexer);
            if (c == '`') {
                in_template = false;
                if (braces.size == 0) {
                    break;
                }
            } else if (c == '$' && lexer->lookahead == '{') {
                advance(lexer);
                array_push(&braces, 0);
                in_template = false;
            }
        } else if (c == '\'' || c == '"') {
            scan_javascript_quoted_string(lexer, c);
        } else {
            advance(lexer);
            if (c == '`') {
                in_template = true;
            } else if (c == '{') {
                (*array_back(&braces))++;
            } else if (c == '}') {
                if (*array_back(&braces) == 0) {
                    braces.size--;
                    in_template = true;
                } else {
                    (*array_back(&braces))--;
                }
            }
        }
    }
    array_delete(&braces);
}

// Like `scan_svelte_raw_text`, but designed to operate inside the parentheses
// of a `#snippet` definition. Consumes everything until just before the next
// balanced parenthesis.
static bool scan_svelte_raw_text_snippet(TSLexer *lexer) {
    while (iswspace(lexer->lookahead)) {
        skip(lexer);
    }
    lexer->result_symbol = SVELTE_RAW_TEXT_SNIPPET_ARGUMENTS;
    uint32_t paren_level = 0;
    bool advanced_once = false;
    while (!lexer->eof(lexer)) {
        switch (lexer->lookahead) {
            case '/':
                advance(lexer);
                if (lexer->lookahead == '*') {
                    scan_javascript_block_comment(lexer);
                } else if (lexer->lookahead == '/') {
                    scan_javascript_line_comment(lexer);
                }
                break;
            case '\\':
                // Escape mode. Advance again.
                advance(lexer);
                break;
            case '"':
            case '\'':
                // A quoted string is starting. Advance past the end of the
                // closing delimiter.
                scan_javascript_quoted_string(lexer, lexer->lookahead);
                break;
            case '`':
                // A template string is starting. Advance past the end of the
                // closing delimiter.
                scan_javascript_template_string(lexer);
                break;
            case ')':
                if (paren_level == 0) {
                    lexer->mark_end(lexer);
                    return advanced_once;
                }
                advance(lexer);
                paren_level--;
                break;
            case '(':
                advance(lexer);
                paren_level++;
                break;
            default:
                advance(lexer);
                break;
        }
        advanced_once = true;
    }
    return false;
}

static bool scan_svelte_raw_text(TSLexer *lexer, const bool *valid_symbols) {
    while (iswspace(lexer->lookahead)) {
        skip(lexer);
    }

    if ((lexer->lookahead == '@' && valid_symbols[AT]) || (lexer->lookahead == '#' && valid_symbols[HASH]) ||
        (lexer->lookahead == ':' && valid_symbols[COLON])) {
        return false;
    }

    // The presence of a special Svelte sigil disqualifies this as a raw text
    // node. This helps us distinguish those nodes from things like `{:else}`.
    bool has_sigil = lexer->lookahead == '@' || lexer->lookahead == '#' || lexer->lookahead == ':';
    if (has_sigil) {
        return false;
    }

    // Keep track of whether we've advanced even once. If we haven't, then that
    // implies we've encountered `{}``, which isn't a valid `svelte_raw_text`
    // node.
    bool advanced_once = false;

    if (lexer->lookahead == '/' && valid_symbols[SLASH]) {
        advance(lexer);
        if (lexer->lookahead == '*') {
            return scan_javascript_block_comment(lexer);
        }
        if (lexer->lookahead != '/') { // JavaScript comment
            return false;
        }

        advanced_once = true;
    }

    lexer->result_symbol = valid_symbols[SVELTE_RAW_TEXT_EACH] ? SVELTE_RAW_TEXT_EACH : SVELTE_RAW_TEXT;

    uint32_t brace_level = 0;

    // We're searching for a balanced `}`, but along the way we have to
    // consider characters that might put us into contexts for which braces
    // have a different meaning. For instance: a brace inside a comment
    // shouldn't count toward brace balancing, nor should a brace inside of a
    // string.
    while (!lexer->eof(lexer)) {
        switch (lexer->lookahead) {
            case '/':
                advance(lexer);
                advanced_once = true;
                if (lexer->lookahead == '*') {
                    scan_javascript_block_comment(lexer);
                } else if (lexer->lookahead == '/') {
                    scan_javascript_line_comment(lexer);
                }
                break;
            case '\\':
                // Escape mode. Advance again.
                advance(lexer);
                advanced_once = true;
                break;
            case '"':
            case '\'':
                // A quoted string is starting. Advance past the end of the
                // closing delimiter.
                scan_javascript_quoted_string(lexer, lexer->lookahead);
                advanced_once = true;
                break;
            case '`':
                // A template string is starting. Advance past the end of the
                // closing delimiter.
                scan_javascript_template_string(lexer);
                advanced_once = true;
                break;
            case '}':
                if (brace_level == 0) {
                    lexer->mark_end(lexer);
                    return advanced_once;
                }
                advance(lexer);
                brace_level--;
                advanced_once = true;
                break;

            case '{':
                advance(lexer);
                brace_level++;
                advanced_once = true;
                break;

            case 'a':
                if (lexer->result_symbol == SVELTE_RAW_TEXT_EACH) {
                    lexer->mark_end(lexer);
                    advance(lexer);
                    advanced_once = true;
                    if (lexer->lookahead == 's') {
                        advance(lexer);
                        if (iswspace(lexer->lookahead)) {
                            return advanced_once;
                        }
                    }
                } else {
                    advance(lexer);
                    advanced_once = true;
                }
                break;

            default:
                advance(lexer);
                advanced_once = true;
                break;
        }
    }

    return false;
}

static bool scan_svelte(Scanner *scanner, TSLexer *lexer, const bool *valid_symbols) {
    bool in_raw_text =
        valid_symbols[RAW_TEXT] && !valid_symbols[START_TAG_NAME] && !valid_symbols[END_TAG_NAME];
    if (!in_raw_text) {
        if (valid_symbols[SVELTE_RAW_TEXT_SNIPPET_ARGUMENTS]) {
            return scan_svelte_raw_text_snippet(lexer);
        }
        if (valid_symbols[SVELTE_RAW_TEXT] || valid_symbols[SVELTE_RAW_TEXT_EACH]) {
            return scan_svelte_raw_text(lexer, valid_symbols);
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
