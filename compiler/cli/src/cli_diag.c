#include "cli_internal.h"

#include <stdio.h>
#include <string.h>

static const char *stage_name(DiagnosticStage st) {
    switch (st) {
    case DIAGNOSTIC_STAGE_DRIVER: return "DRIVER";
    case DIAGNOSTIC_STAGE_PROJECT: return "PROJECT";
    case DIAGNOSTIC_STAGE_PARSE: return "PARSE";
    case DIAGNOSTIC_STAGE_SEMANTIC: return "SEMANTIC";
    case DIAGNOSTIC_STAGE_IR: return "IR";
    case DIAGNOSTIC_STAGE_LINK: return "LINK";
    }
    return "UNKNOWN";
}

static const char *severity_name(DiagnosticSeverity sev) {
    switch (sev) {
    case DIAGNOSTIC_SEVERITY_ERROR: return "error";
    case DIAGNOSTIC_SEVERITY_WARNING: return "warning";
    case DIAGNOSTIC_SEVERITY_INFO: return "info";
    }
    return "error";
}

static const char *severity_ansi(DiagnosticSeverity sev) {
    switch (sev) {
    case DIAGNOSTIC_SEVERITY_ERROR: return "\x1b[1;31m";
    case DIAGNOSTIC_SEVERITY_WARNING: return "\x1b[1;33m";
    case DIAGNOSTIC_SEVERITY_INFO: return "\x1b[1;36m";
    }
    return "";
}

static const char *lookup_display_path(const CliDiagContext *dctx, const Source *src) {
    if (src == NULL) return NULL;
    for (size_t i = 0; i < dctx->display_map_count; ++i) {
        if (dctx->display_map[i].source == src && dctx->display_map[i].display_path != NULL) {
            return dctx->display_map[i].display_path;
        }
    }
    return src->path;
}

static void write_json_escaped(FILE *out, const uint8_t *data, size_t len) {
    fputc('"', out);
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = data[i];
        switch (c) {
        case '"': fputs("\\\"", out); break;
        case '\\': fputs("\\\\", out); break;
        case '\b': fputs("\\b", out); break;
        case '\f': fputs("\\f", out); break;
        case '\n': fputs("\\n", out); break;
        case '\r': fputs("\\r", out); break;
        case '\t': fputs("\\t", out); break;
        default:
            if (c < 0x20u) {
                fprintf(out, "\\u%04x", (unsigned)c);
            } else {
                fputc((int)c, out);
            }
            break;
        }
    }
    fputc('"', out);
}

CliDiagContext cli_diag_ctx_make(const CliOptions *opts, const CliEnv *env) {
    CliDiagContext dctx;
    memset(&dctx, 0, sizeof(dctx));
    dctx.format = opts->diag_format;
    dctx.err_stream = (env->err_stream != NULL) ? env->err_stream : stderr;

    if (opts->diag_format == CLI_DIAG_FORMAT_JSONL) {
        dctx.use_color = false;
    } else if (opts->color_mode == CLI_COLOR_ALWAYS) {
        dctx.use_color = true;
    } else if (opts->color_mode == CLI_COLOR_NEVER) {
        dctx.use_color = false;
    } else {
        bool no_color = (env->env_no_color != NULL && env->env_no_color[0] != '\0');
        dctx.use_color = env->stderr_is_tty && !no_color;
    }
    return dctx;
}

static void emit_text_diagnostic(const CliDiagContext *dctx, const Diagnostic *diag) {
    FILE *err = dctx->err_stream;
    const char *sev = severity_name(diag->severity);
    const char *stg = stage_name(diag->stage);
    const char *col_on = dctx->use_color ? severity_ansi(diag->severity) : "";
    const char *col_bold = dctx->use_color ? "\x1b[1m" : "";
    const char *col_off = dctx->use_color ? "\x1b[0m" : "";

    SourceLocation loc = {0, 0};
    bool has_loc = false;
    const char *dpath = NULL;
    if (diag->source != NULL) {
        dpath = lookup_display_path(dctx, diag->source);
        if (solid_source_get_location(diag->source, diag->span.begin, &loc)) {
            has_loc = true;
        }
    }

    if (dpath != NULL && has_loc) {
        fprintf(err, "%s%s:%zu:%zu:%s ", col_bold, dpath, loc.line, loc.column, col_off);
    } else if (dpath != NULL) {
        fprintf(err, "%s%s:%s ", col_bold, dpath, col_off);
    }

    fprintf(err, "%s%s[%s-%04u]%s", col_on, sev, stg, (unsigned)diag->code, col_off);
    if (diag->message.length > 0 && diag->message.data != NULL) {
        fprintf(err, ": %.*s", (int)diag->message.length, (const char *)diag->message.data);
    }
    fputc('\n', err);

    if (has_loc && diag->source != NULL && loc.line >= 1 && loc.line <= diag->source->line_count) {
        size_t line_start = diag->source->line_starts[loc.line - 1u];
        size_t line_end = (loc.line < diag->source->line_count)
                              ? diag->source->line_starts[loc.line]
                              : diag->source->content.length;
        while (line_end > line_start &&
               (diag->source->content.data[line_end - 1u] == '\n' ||
                diag->source->content.data[line_end - 1u] == '\r')) {
            --line_end;
        }
        size_t line_len = line_end - line_start;

        char lnum_buf[32];
        int gw = snprintf(lnum_buf, sizeof(lnum_buf), "%zu", loc.line);
        if (gw < 1) gw = 1;

        fprintf(err, "  %s | %.*s\n", lnum_buf, (int)line_len, (const char *)(diag->source->content.data + line_start));
        fprintf(err, "  %*s | ", gw, "");

        size_t col0 = (loc.column > 0) ? (loc.column - 1u) : 0u;
        if (col0 > line_len) col0 = line_len;
        for (size_t i = 0; i < col0; ++i) {
            uint8_t ch = diag->source->content.data[line_start + i];
            fputc((ch == '\t') ? '\t' : ' ', err);
        }

        size_t span_end = diag->span.end;
        if (span_end < diag->span.begin) span_end = diag->span.begin;
        if (span_end > line_end) span_end = line_end;
        size_t caret_len = (span_end > diag->span.begin) ? (span_end - diag->span.begin) : 1u;

        fputs(col_on, err);
        fputc('^', err);
        for (size_t i = 1; i < caret_len; ++i) {
            fputc('~', err);
        }
        fputs(col_off, err);
        fputc('\n', err);
    }
}

static void emit_jsonl_diagnostic(const CliDiagContext *dctx, const Diagnostic *diag) {
    FILE *err = dctx->err_stream;
    SourceLocation loc = {0, 0};
    const char *dpath = NULL;
    size_t sb = 0;
    size_t se = 0;

    if (diag->source != NULL) {
        dpath = lookup_display_path(dctx, diag->source);
        (void)solid_source_get_location(diag->source, diag->span.begin, &loc);
        sb = diag->span.begin;
        se = diag->span.end;
    }

    fprintf(err, "{\"stage\":\"%s\",\"code\":%u,\"severity\":\"%s\",\"path\":",
            stage_name(diag->stage), (unsigned)diag->code, severity_name(diag->severity));
    if (dpath != NULL) {
        write_json_escaped(err, (const uint8_t *)dpath, strlen(dpath));
    } else {
        fputs("null", err);
    }
    fprintf(err, ",\"line\":%zu,\"column\":%zu,\"span\":[%zu,%zu],\"message\":",
            loc.line, loc.column, sb, se);
    if (diag->message.data != NULL && diag->message.length > 0) {
        write_json_escaped(err, diag->message.data, diag->message.length);
    } else {
        fputs("\"\"", err);
    }
    fputs("}\n", err);
}

void cli_diag_emit_one(const CliDiagContext *dctx, const Diagnostic *diag) {
    if (diag == NULL) return;
    if (dctx->format == CLI_DIAG_FORMAT_JSONL) {
        emit_jsonl_diagnostic(dctx, diag);
    } else {
        emit_text_diagnostic(dctx, diag);
    }
}

void cli_diag_emit_slice(const CliDiagContext *dctx, DiagnosticSlice diags) {
    for (size_t i = 0; i < diags.count; ++i) {
        cli_diag_emit_one(dctx, &diags.data[i]);
    }
}

void cli_diag_emit_simple(
    const CliDiagContext *dctx,
    DiagnosticStage stage,
    DiagnosticSeverity severity,
    DiagnosticCode code,
    const char *message
) {
    Diagnostic d;
    memset(&d, 0, sizeof(d));
    d.stage = stage;
    d.severity = severity;
    d.code = code;
    d.source = NULL;
    d.span = (Span){0, 0};
    if (message != NULL) {
        d.message = solid_string_view_from_cstr(message);
    }
    cli_diag_emit_one(dctx, &d);
}
