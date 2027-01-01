#define _POSIX_C_SOURCE 200809L
#include "parser.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
    TOK_END, TOK_WORD, TOK_PIPE, TOK_AMP, TOK_IN, TOK_OUT, TOK_APPEND, TOK_ERR,
    TOK_BAD
} token_t;

typedef struct {
    char *data;
    size_t len, cap;
} buffer_t;

void *xrealloc(void *ptr, size_t size) {
    void *p = realloc(ptr, size);
    if (!p) {
        perror("tinyshell");
        exit(1);
    }
    return p;
}

char *xstrdup(const char *s) {
    size_t n = strlen(s) + 1;
    return memcpy(xrealloc(NULL, n), s, n);
}

static void buffer_put(buffer_t *b, char c) {
    if (b->len + 1 >= b->cap) {
        b->cap = b->cap ? b->cap * 2 : 32;
        b->data = xrealloc(b->data, b->cap);
    }
    b->data[b->len++] = c;
    b->data[b->len] = '\0';
}

static void syntax_error(const char *msg) {
    fprintf(stderr, "tinyshell: syntax error: %s\n", msg);
}

/* If *s points at "$?", append the status to b and step over it. */
static int expand_status(const char **s, int last_status, buffer_t *b) {
    if ((*s)[0] != '$' || (*s)[1] != '?') return 0;
    char num[16];
    snprintf(num, sizeof(num), "%d", last_status);
    for (const char *p = num; *p; p++) buffer_put(b, *p);
    *s += 2;
    return 1;
}

/* Read a word, removing quotes and backslashes. Returns NULL on error. */
static char *read_word(const char **s, int last_status) {
    buffer_t b = {0};
    /* an empty quoted string ('') is still a word */
    b.cap = 32;
    b.data = xrealloc(NULL, b.cap);
    b.data[0] = '\0';

    while (**s && !strchr(" \t\n|&<>;()", **s)) {
        char c = **s;
        if (c == '\\') {
            (*s)++;
            if (!**s || **s == '\n') {
                syntax_error("nothing after backslash");
                goto fail;
            }
            buffer_put(&b, *(*s)++);
        } else if (c == '\'' || c == '"') {
            (*s)++;
            while (**s && **s != c) {
                if (c == '"') {
                    if (expand_status(s, last_status, &b)) continue;
                    if (**s == '\\' && (*s)[1] && strchr("\"\\$", (*s)[1])) (*s)++;
                }
                buffer_put(&b, *(*s)++);
            }
            if (!**s) {
                syntax_error("unterminated quote");
                goto fail;
            }
            (*s)++;
        } else if (!expand_status(s, last_status, &b)) {
            buffer_put(&b, *(*s)++);
        }
    }
    return b.data;

fail:
    free(b.data);
    return NULL;
}

static token_t next_token(const char **s, int last_status, char **word) {
    *word = NULL;
    while (**s && strchr(" \t\n", **s)) (*s)++;

    switch (**s) {
    case '\0':
    case '#':
        return TOK_END;
    case '|':
        (*s)++;
        if (**s == '|') {
            syntax_error("'||' is not supported");
            return TOK_BAD;
        }
        return TOK_PIPE;
    case '&':
        (*s)++;
        if (**s == '&') {
            syntax_error("'&&' is not supported");
            return TOK_BAD;
        }
        return TOK_AMP;
    case '<':
        (*s)++;
        return TOK_IN;
    case '>':
        (*s)++;
        if (**s != '>') return TOK_OUT;
        (*s)++;
        return TOK_APPEND;
    case ';':
    case '(':
    case ')':
        syntax_error("';', '(' and ')' are not supported");
        return TOK_BAD;
    default:
        break;
    }
    if ((*s)[0] == '2' && (*s)[1] == '>') {
        *s += 2;
        if (**s == '>' || **s == '&') {
            syntax_error("only 'command 2> file' is supported for stderr");
            return TOK_BAD;
        }
        return TOK_ERR;
    }
    *word = read_word(s, last_status);
    return *word ? TOK_WORD : TOK_BAD;
}

static void add_arg(command_t *c, char *word) {
    c->argv = xrealloc(c->argv, (c->argc + 2) * sizeof(*c->argv));
    c->argv[c->argc++] = word;
    c->argv[c->argc] = NULL;
}

static void add_redir(command_t *c, redir_type_t type, char *path) {
    c->redirs = xrealloc(c->redirs, (c->nredirs + 1) * sizeof(*c->redirs));
    c->redirs[c->nredirs].type = type;
    c->redirs[c->nredirs++].path = path;
}

static command_t *add_command(pipeline_t *p) {
    p->cmds = xrealloc(p->cmds, (p->ncmds + 1) * sizeof(*p->cmds));
    command_t *c = &p->cmds[p->ncmds++];
    memset(c, 0, sizeof(*c));
    return c;
}

void pipeline_free(pipeline_t *p) {
    for (size_t i = 0; i < p->ncmds; i++) {
        command_t *c = &p->cmds[i];
        for (size_t j = 0; j < c->argc; j++) free(c->argv[j]);
        for (size_t j = 0; j < c->nredirs; j++) free(c->redirs[j].path);
        free(c->argv);
        free(c->redirs);
    }
    free(p->cmds);
    memset(p, 0, sizeof(*p));
}

int parse_line(const char *line, int last_status, pipeline_t *out) {
    memset(out, 0, sizeof(*out));
    command_t *cmd = add_command(out);

    for (;;) {
        char *word;
        token_t tok = next_token(&line, last_status, &word);

        switch (tok) {
        case TOK_WORD:
            add_arg(cmd, word);
            break;
        case TOK_IN:
        case TOK_OUT:
        case TOK_APPEND:
        case TOK_ERR: {
            char *path;
            token_t next = next_token(&line, last_status, &path);
            if (next != TOK_WORD) {
                if (next != TOK_BAD) syntax_error("expected a file name after redirection");
                goto fail;
            }
            add_redir(cmd, tok == TOK_IN ? REDIR_IN : tok == TOK_OUT ? REDIR_OUT :
                           tok == TOK_APPEND ? REDIR_APPEND : REDIR_ERR, path);
            break;
        }
        case TOK_PIPE:
            if (cmd->argc == 0) {
                syntax_error("missing command before '|'");
                goto fail;
            }
            cmd = add_command(out);
            break;
        case TOK_AMP:
            if (next_token(&line, last_status, &word) != TOK_END) {
                free(word);
                syntax_error("'&' must be at the end of the line");
                goto fail;
            }
            out->background = 1;
            /* fall through */
        case TOK_END:
            if (cmd->argc > 0) return 1;
            if (out->ncmds == 1 && cmd->nredirs == 0 && !out->background) {
                pipeline_free(out);
                return 0;
            }
            syntax_error("missing command");
            goto fail;
        case TOK_BAD:
            goto fail;
        }
    }

fail:
    pipeline_free(out);
    return -1;
}
