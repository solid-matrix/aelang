#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#endif

#include "cli_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum CliTestStatus {
    CLI_TEST_PASS = 0,
    CLI_TEST_FAIL = 1,
    CLI_TEST_TIMEOUT = 2,
    CLI_TEST_CRASH = 3,
} CliTestStatus;

typedef struct CliTestResult {
    uint32_t test_idx;
    CliTestStatus status;
    uint64_t duration_ms;
    char reason[256];
    char *stdout_data;
    size_t stdout_len;
    char *stderr_data;
    size_t stderr_len;
} CliTestResult;

static bool sv_contains_cstr(StringView hay, const char *needle) {
    if (needle == NULL || needle[0] == '\0') return true;
    size_t nlen = strlen(needle);
    if (nlen > hay.length || hay.data == NULL) return false;
    for (size_t i = 0; i + nlen <= hay.length; ++i) {
        if (memcmp(hay.data + i, needle, nlen) == 0) return true;
    }
    return false;
}

static bool bytes_contains_sv(const char *hay, size_t hay_len, StringView needle) {
    if (needle.length == 0u) return true;
    if (hay == NULL || needle.data == NULL || needle.length > hay_len) return false;
    for (size_t i = 0; i + needle.length <= hay_len; ++i) {
        if (memcmp(hay + i, needle.data, needle.length) == 0) return true;
    }
    return false;
}

static const char *find_bytes(const char *hay, size_t hay_len, size_t start, const char *needle, size_t nlen) {
    if (hay == NULL || needle == NULL || nlen == 0u || start + nlen > hay_len) return NULL;
    for (size_t i = start; i + nlen <= hay_len; ++i) {
        if (memcmp(hay + i, needle, nlen) == 0) return hay + i;
    }
    return NULL;
}

static char *dup_heap_bytes(const char *src, size_t len) {
    if (src == NULL || len == 0u) return NULL;
    char *copy = (char *)ae_malloc(len + 1u);
    memcpy(copy, src, len);
    copy[len] = '\0';
    return copy;
}

static void write_json_escaped(FILE *out, const char *data, size_t len) {
    fputc('"', out);
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)data[i];
        switch (c) {
        case '"':  fputs("\\\"", out); break;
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

static bool use_color_for_out(const CliOptions *opts, const CliEnv *env) {
    if (opts->diag_format != CLI_DIAG_FORMAT_TEXT) return false;
    if (opts->color_mode == CLI_COLOR_ALWAYS) return true;
    if (opts->color_mode == CLI_COLOR_NEVER) return false;
    if (env->env_no_color != NULL && env->env_no_color[0] != '\0') return false;
    return env->stderr_is_tty;
}

static const char *status_name_lower(CliTestStatus s) {
    switch (s) {
    case CLI_TEST_PASS:    return "pass";
    case CLI_TEST_FAIL:    return "fail";
    case CLI_TEST_TIMEOUT: return "timeout";
    case CLI_TEST_CRASH:   return "crash";
    }
    return "fail";
}

static const char *status_name_upper(CliTestStatus s) {
    switch (s) {
    case CLI_TEST_PASS:    return "PASS";
    case CLI_TEST_FAIL:    return "FAIL";
    case CLI_TEST_TIMEOUT: return "TIMEOUT";
    case CLI_TEST_CRASH:   return "CRASH";
    }
    return "FAIL";
}

void cli_test_print_list(
    const SemanticProgram *prog,
    const CliOptions *opts,
    const CliEnv *env
) {
    FILE *out = (env->out_stream != NULL) ? env->out_stream : stdout;
    for (size_t i = 0; i < prog->tests.count; ++i) {
        const SemanticTestCase *tc = &prog->tests.data[i];
        if (!sv_contains_cstr(tc->qualified_name, opts->test_filter)) continue;
        if (opts->diag_format == CLI_DIAG_FORMAT_JSONL) {
            fputs("{\"type\":\"test\",\"name\":", out);
            write_json_escaped(out, (const char *)tc->qualified_name.data, tc->qualified_name.length);
            fprintf(out, ",\"expect_trap\":%s,\"expect_trap_msg\":", tc->expect_trap ? "true" : "false");
            if (tc->has_expect_trap_msg) {
                write_json_escaped(out, (const char *)tc->expect_trap_msg.data, tc->expect_trap_msg.length);
            } else {
                fputs("null", out);
            }
            fputs("}\n", out);
        } else {
            fwrite(tc->qualified_name.data, 1, tc->qualified_name.length, out);
            if (tc->expect_trap) {
                if (tc->has_expect_trap_msg) {
                    fprintf(out, " [expect_trap(\"%.*s\")]",
                            (int)tc->expect_trap_msg.length, (const char *)tc->expect_trap_msg.data);
                } else {
                    fputs(" [expect_trap]", out);
                }
            }
            fputc('\n', out);
        }
    }
}

static void run_single_isolated_case(
    const SemanticProgram *prog,
    const char *test_exe_path,
    const char *cwd,
    uint64_t timeout_ms,
    uint32_t test_idx,
    CliTestResult *out_res
) {
    const SemanticTestCase *tc = &prog->tests.data[test_idx];
    out_res->test_idx = test_idx;

    char idx_buf[32];
    snprintf(idx_buf, sizeof(idx_buf), "%u", (unsigned)test_idx);
    const char *argv[3] = {test_exe_path, "-1", idx_buf};

    CliCaptureResult rp = cli_run_process_captured(argv, 3u, cwd, timeout_ms);
    out_res->duration_ms = rp.duration_ms;
    out_res->stdout_data = rp.stdout_data;
    out_res->stdout_len = rp.stdout_len;
    out_res->stderr_data = rp.stderr_data;
    out_res->stderr_len = rp.stderr_len;
    rp.stdout_data = NULL;
    rp.stderr_data = NULL;

    if (!rp.spawned) {
        out_res->status = CLI_TEST_CRASH;
        snprintf(out_res->reason, sizeof(out_res->reason), "failed to execute test binary");
        return;
    }
    if (rp.timed_out) {
        out_res->status = CLI_TEST_TIMEOUT;
        snprintf(out_res->reason, sizeof(out_res->reason), "exceeded timeout (%llu ms)", (unsigned long long)timeout_ms);
        return;
    }

    if (!tc->expect_trap) {
        if (!rp.signaled && rp.exit_code == 0) {
            out_res->status = CLI_TEST_PASS;
        } else if (!rp.signaled && rp.exit_code == 135) {
            out_res->status = CLI_TEST_FAIL;
            snprintf(out_res->reason, sizeof(out_res->reason), "assertion failed");
        } else if (!rp.signaled && rp.exit_code == 134) {
            out_res->status = CLI_TEST_FAIL;
            snprintf(out_res->reason, sizeof(out_res->reason), "unexpected trap");
        } else {
            out_res->status = CLI_TEST_CRASH;
            snprintf(out_res->reason, sizeof(out_res->reason), "crashed with exit code %d", rp.exit_code);
        }
    } else {
        if (!rp.signaled && rp.exit_code == 134) {
            if (!tc->has_expect_trap_msg ||
                bytes_contains_sv(out_res->stderr_data, out_res->stderr_len, tc->expect_trap_msg)) {
                out_res->status = CLI_TEST_PASS;
            } else {
                out_res->status = CLI_TEST_FAIL;
                snprintf(
                    out_res->reason, sizeof(out_res->reason),
                    "trap message did not contain '%.*s'",
                    (int)tc->expect_trap_msg.length, (const char *)tc->expect_trap_msg.data
                );
            }
        } else if (!rp.signaled && rp.exit_code == 0) {
            out_res->status = CLI_TEST_FAIL;
            snprintf(out_res->reason, sizeof(out_res->reason), "expected trap, but test returned normally");
        } else if (!rp.signaled && rp.exit_code == 135) {
            out_res->status = CLI_TEST_FAIL;
            snprintf(out_res->reason, sizeof(out_res->reason), "test assertion failed (not a trap)");
        } else {
            out_res->status = CLI_TEST_CRASH;
            snprintf(out_res->reason, sizeof(out_res->reason), "crashed with exit code %d instead of trap", rp.exit_code);
        }
    }
}

typedef struct BatchStreamState {
    const uint32_t *test_indices;
    size_t count;
    size_t cur_idx;
    bool cur_started;
    size_t scan_cursor;
    uint64_t start_ms[128];
    uint64_t end_ms[128];
    bool has_start[128];
    bool has_end[128];
} BatchStreamState;

static bool batch_stream_on_chunk(void *user_ctx, const CliStreamChunkInfo *info) {
    if (info->is_stderr) return false;
    BatchStreamState *st = (BatchStreamState *)user_ctx;
    bool reset_timeout = false;

    /* Back up up to 64 bytes before newly arrived chunk to match markers split across read() boundaries */
    size_t search_from = st->scan_cursor;
    if (info->added_offset > 64u && info->added_offset - 64u > search_from) {
        search_from = info->added_offset - 64u;
    }

    while (st->cur_idx < st->count) {
        uint32_t tidx = st->test_indices[st->cur_idx];
        if (!st->cur_started) {
            char begin_tok[64];
            int blen = snprintf(begin_tok, sizeof(begin_tok), "\n__AE_TEST_MARK_BEGIN__ %u\n", (unsigned)tidx);
            const char *found = find_bytes(info->full_buf, info->full_len, search_from, begin_tok, (size_t)blen);
            if (found == NULL) break;
            st->has_start[st->cur_idx] = true;
            st->start_ms[st->cur_idx] = info->now_ms;
            st->cur_started = true;
            st->scan_cursor = (size_t)(found - info->full_buf) + (size_t)blen;
            search_from = st->scan_cursor;
            reset_timeout = true;
        } else {
            char end_ok_tok[64], end_fail_tok[64];
            int oklen = snprintf(end_ok_tok, sizeof(end_ok_tok), "\n__AE_TEST_MARK_END__ %u 0\n", (unsigned)tidx);
            int flen = snprintf(end_fail_tok, sizeof(end_fail_tok), "\n__AE_TEST_MARK_END__ %u 135\n", (unsigned)tidx);
            const char *oe_ok = find_bytes(info->full_buf, info->full_len, search_from, end_ok_tok, (size_t)oklen);
            const char *oe_fl = find_bytes(info->full_buf, info->full_len, search_from, end_fail_tok, (size_t)flen);
            const char *found = NULL;
            size_t flen_hit = 0u;
            if (oe_ok != NULL && (oe_fl == NULL || oe_ok < oe_fl)) {
                found = oe_ok;
                flen_hit = (size_t)oklen;
            } else if (oe_fl != NULL) {
                found = oe_fl;
                flen_hit = (size_t)flen;
            }
            if (found == NULL) break;
            st->has_end[st->cur_idx] = true;
            st->end_ms[st->cur_idx] = info->now_ms;
            st->cur_started = false;
            st->scan_cursor = (size_t)(found - info->full_buf) + flen_hit;
            search_from = st->scan_cursor;
            st->cur_idx += 1u;
            reset_timeout = true;
        }
    }
    return reset_timeout;
}

static void run_normal_batch(
    const char *test_exe_path,
    const char *cwd,
    uint64_t timeout_ms,
    const uint32_t *test_indices,
    const size_t *result_slots,
    size_t count,
    CliTestResult *all_results
) {
    size_t pos = 0;
    while (pos < count) {
        size_t chunk = count - pos;
        if (chunk > 128u) chunk = 128u;

        const char *argv[130];
        char num_bufs[128][16];
        argv[0] = test_exe_path;
        argv[1] = "-b";
        for (size_t i = 0; i < chunk; ++i) {
            snprintf(num_bufs[i], sizeof(num_bufs[i]), "%u", (unsigned)test_indices[pos + i]);
            argv[2u + i] = num_bufs[i];
        }

        BatchStreamState bstate;
        memset(&bstate, 0, sizeof(bstate));
        bstate.test_indices = test_indices + pos;
        bstate.count = chunk;

        CliCaptureResult rp = cli_run_process_streaming(
            argv, 2u + chunk, cwd, timeout_ms, batch_stream_on_chunk, &bstate
        );
        uint64_t finish_ms = cli_monotonic_ms();

        if (!rp.spawned) {
            for (size_t i = 0; i < chunk; ++i) {
                CliTestResult *r = &all_results[result_slots[pos + i]];
                r->test_idx = test_indices[pos + i];
                r->status = CLI_TEST_CRASH;
                snprintf(r->reason, sizeof(r->reason), "failed to execute test binary");
            }
            cli_capture_result_free(&rp);
            pos += chunk;
            continue;
        }

        size_t out_cur = 0;
        size_t err_cur = 0;
        size_t advanced = 0;

        for (size_t i = 0; i < chunk; ++i) {
            uint32_t tidx = test_indices[pos + i];
            CliTestResult *r = &all_results[result_slots[pos + i]];
            r->test_idx = tidx;

            char begin_tok[64], end_ok_tok[64], end_fail_tok[64];
            int blen = snprintf(begin_tok, sizeof(begin_tok), "\n__AE_TEST_MARK_BEGIN__ %u\n", (unsigned)tidx);
            int oklen = snprintf(end_ok_tok, sizeof(end_ok_tok), "\n__AE_TEST_MARK_END__ %u 0\n", (unsigned)tidx);
            int flen = snprintf(end_fail_tok, sizeof(end_fail_tok), "\n__AE_TEST_MARK_END__ %u 135\n", (unsigned)tidx);

            const char *ob = find_bytes(rp.stdout_data, rp.stdout_len, out_cur, begin_tok, (size_t)blen);
            const char *eb = find_bytes(rp.stderr_data, rp.stderr_len, err_cur, begin_tok, (size_t)blen);

            if (ob == NULL && eb == NULL) {
                /* Process crashed before starting this test (e.g. startup failure) */
                r->duration_ms = rp.duration_ms;
                r->stdout_data = dup_heap_bytes(rp.stdout_data + out_cur, rp.stdout_len - out_cur);
                r->stdout_len = (r->stdout_data != NULL) ? (rp.stdout_len - out_cur) : 0u;
                r->stderr_data = dup_heap_bytes(rp.stderr_data + err_cur, rp.stderr_len - err_cur);
                r->stderr_len = (r->stderr_data != NULL) ? (rp.stderr_len - err_cur) : 0u;
                if (rp.timed_out) {
                    r->status = CLI_TEST_TIMEOUT;
                    snprintf(r->reason, sizeof(r->reason), "exceeded timeout (%llu ms)", (unsigned long long)timeout_ms);
                } else {
                    r->status = CLI_TEST_CRASH;
                    snprintf(r->reason, sizeof(r->reason), "crashed before test start (exit code %d)", rp.exit_code);
                }
                advanced = i + 1u;
                break;
            }

            size_t ob_end = (ob != NULL) ? (size_t)(ob - rp.stdout_data) + (size_t)blen : out_cur;
            size_t eb_end = (eb != NULL) ? (size_t)(eb - rp.stderr_data) + (size_t)blen : err_cur;

            const char *oe_ok = find_bytes(rp.stdout_data, rp.stdout_len, ob_end, end_ok_tok, (size_t)oklen);
            const char *oe_fl = find_bytes(rp.stdout_data, rp.stdout_len, ob_end, end_fail_tok, (size_t)flen);
            const char *oe = NULL;
            size_t oe_len = 0;
            bool ended_ok = false;
            if (oe_ok != NULL && (oe_fl == NULL || oe_ok < oe_fl)) {
                oe = oe_ok;
                oe_len = (size_t)oklen;
                ended_ok = true;
            } else if (oe_fl != NULL) {
                oe = oe_fl;
                oe_len = (size_t)flen;
                ended_ok = false;
            }

            if (oe != NULL) {
                size_t o_slice_len = (size_t)(oe - (rp.stdout_data + ob_end));
                size_t e_slice_len = 0u;
                size_t next_err_cur = err_cur;

                if (eb != NULL) {
                    const char *ee = find_bytes(
                        rp.stderr_data, rp.stderr_len, eb_end,
                        ended_ok ? end_ok_tok : end_fail_tok,
                        oe_len
                    );
                    if (ee != NULL) {
                        e_slice_len = (size_t)(ee - (rp.stderr_data + eb_end));
                        next_err_cur = (size_t)(ee - rp.stderr_data) + oe_len;
                    } else {
                        /* Stderr end marker missing/desynced: bound to next test's BEGIN marker
                         * so we NEVER swallow subsequent tests' stderr in the same batch! */
                        const char *next_eb = NULL;
                        if (i + 1u < chunk) {
                            char next_tok[64];
                            int nlen = snprintf(
                                next_tok, sizeof(next_tok),
                                "\n__AE_TEST_MARK_BEGIN__ %u\n",
                                (unsigned)test_indices[pos + i + 1u]
                            );
                            next_eb = find_bytes(rp.stderr_data, rp.stderr_len, eb_end, next_tok, (size_t)nlen);
                        }
                        if (next_eb != NULL) {
                            e_slice_len = (size_t)(next_eb - (rp.stderr_data + eb_end));
                            next_err_cur = (size_t)(next_eb - rp.stderr_data);
                        } else if (i + 1u == chunk) {
                            e_slice_len = rp.stderr_len - eb_end;
                            next_err_cur = rp.stderr_len;
                        } else {
                            e_slice_len = 0u;
                            next_err_cur = eb_end;
                        }
                    }
                }

                r->stdout_data = dup_heap_bytes(rp.stdout_data + ob_end, o_slice_len);
                r->stdout_len = (r->stdout_data != NULL) ? o_slice_len : 0u;
                r->stderr_data = dup_heap_bytes(rp.stderr_data + eb_end, e_slice_len);
                r->stderr_len = (r->stderr_data != NULL) ? e_slice_len : 0u;
                if (bstate.has_start[i] && bstate.has_end[i] && bstate.end_ms[i] >= bstate.start_ms[i]) {
                    r->duration_ms = bstate.end_ms[i] - bstate.start_ms[i];
                } else {
                    r->duration_ms = 0u;
                }
                if (ended_ok) {
                    r->status = CLI_TEST_PASS;
                } else {
                    r->status = CLI_TEST_FAIL;
                    snprintf(r->reason, sizeof(r->reason), "assertion failed");
                }
                out_cur = (size_t)(oe - rp.stdout_data) + oe_len;
                err_cur = next_err_cur;
                advanced = i + 1u;
            } else {
                /* Process terminated inside this test (assert abort 135, unexpected trap 134, timeout, or crash) */
                size_t o_rem = rp.stdout_len - ob_end;
                size_t e_rem = (eb != NULL) ? (rp.stderr_len - eb_end) : (rp.stderr_len - err_cur);
                const char *e_src = (eb != NULL) ? (rp.stderr_data + eb_end) : (rp.stderr_data + err_cur);
                r->stdout_data = dup_heap_bytes(rp.stdout_data + ob_end, o_rem);
                r->stdout_len = (r->stdout_data != NULL) ? o_rem : 0u;
                r->stderr_data = dup_heap_bytes(e_src, e_rem);
                r->stderr_len = (r->stderr_data != NULL) ? e_rem : 0u;
                if (bstate.has_start[i] && finish_ms >= bstate.start_ms[i]) {
                    r->duration_ms = finish_ms - bstate.start_ms[i];
                } else {
                    r->duration_ms = rp.duration_ms;
                }

                if (rp.timed_out) {
                    r->status = CLI_TEST_TIMEOUT;
                    snprintf(r->reason, sizeof(r->reason), "exceeded timeout (%llu ms)", (unsigned long long)timeout_ms);
                } else if (!rp.signaled && rp.exit_code == 135) {
                    r->status = CLI_TEST_FAIL;
                    snprintf(r->reason, sizeof(r->reason), "assertion failed");
                } else if (!rp.signaled && rp.exit_code == 134) {
                    r->status = CLI_TEST_FAIL;
                    snprintf(r->reason, sizeof(r->reason), "unexpected trap");
                } else {
                    r->status = CLI_TEST_CRASH;
                    snprintf(r->reason, sizeof(r->reason), "crashed with exit code %d", rp.exit_code);
                }
                advanced = i + 1u;
                break;
            }
        }

        cli_capture_result_free(&rp);
        if (advanced == 0u) advanced = 1u;
        pos += advanced;
    }
}

typedef struct CliTestWorkItem {
    bool is_batch;
    uint32_t single_test_idx;
    size_t single_res_slot;
    const uint32_t *batch_test_indices;
    const size_t *batch_res_slots;
    size_t batch_count;
} CliTestWorkItem;

typedef struct CliTestPoolCtx {
    const SemanticProgram *prog;
    const char *test_exe_path;
    const char *cwd;
    uint64_t timeout_ms;
    const CliTestWorkItem *items;
    size_t item_count;
    CliTestResult *results;
    size_t next_item;
#ifdef _WIN32
    CRITICAL_SECTION lock;
#else
    pthread_mutex_t lock;
#endif
} CliTestPoolCtx;

static void execute_work_item(const CliTestPoolCtx *pctx, const CliTestWorkItem *w) {
    if (!w->is_batch) {
        run_single_isolated_case(
            pctx->prog, pctx->test_exe_path, pctx->cwd, pctx->timeout_ms,
            w->single_test_idx, &pctx->results[w->single_res_slot]
        );
    } else {
        run_normal_batch(
            pctx->test_exe_path, pctx->cwd, pctx->timeout_ms,
            w->batch_test_indices, w->batch_res_slots, w->batch_count, pctx->results
        );
    }
}

static void pool_worker_loop(CliTestPoolCtx *pctx) {
    for (;;) {
        size_t idx = 0;
#ifdef _WIN32
        EnterCriticalSection(&pctx->lock);
        idx = pctx->next_item++;
        LeaveCriticalSection(&pctx->lock);
#else
        pthread_mutex_lock(&pctx->lock);
        idx = pctx->next_item++;
        pthread_mutex_unlock(&pctx->lock);
#endif
        if (idx >= pctx->item_count) break;
        execute_work_item(pctx, &pctx->items[idx]);
    }
}

#ifdef _WIN32
static DWORD WINAPI pool_worker_win32(LPVOID arg) {
    pool_worker_loop((CliTestPoolCtx *)arg);
    return 0;
}
#else
static void *pool_worker_posix(void *arg) {
    pool_worker_loop((CliTestPoolCtx *)arg);
    return NULL;
}
#endif

static void print_indented_block(FILE *out, const char *label, const char *data, size_t len) {
    if (data == NULL || len == 0u) return;
    fprintf(out, "  --- %s ---\n", label);
    size_t pos = 0;
    while (pos < len) {
        size_t nl = pos;
        while (nl < len && data[nl] != '\n') nl += 1u;
        size_t line_len = nl - pos;
        if (line_len > 0 && data[pos + line_len - 1u] == '\r') line_len -= 1u;
        fputs("    ", out);
        if (line_len > 0) fwrite(data + pos, 1, line_len, out);
        fputc('\n', out);
        pos = (nl < len) ? (nl + 1u) : len;
    }
}

int cli_test_execute(
    const SemanticProgram *prog,
    const char *test_exe_path,
    const CliOptions *opts,
    const CliEnv *env,
    const CliDiagContext *dctx
) {
    (void)dctx;
    FILE *out = (env->out_stream != NULL) ? env->out_stream : stdout;
    bool color = use_color_for_out(opts, env);
    uint64_t total_t0 = cli_monotonic_ms();

    /* Collect filtered test indices in deterministic discovery order */
    size_t total_tests = prog->tests.count;
    uint32_t *matched = NULL;
    size_t matched_cnt = 0;
    if (total_tests > 0u) {
        matched = (uint32_t *)ae_malloc(total_tests * sizeof(uint32_t));
        for (size_t i = 0; i < total_tests; ++i) {
            if (sv_contains_cstr(prog->tests.data[i].qualified_name, opts->test_filter)) {
                matched[matched_cnt++] = (uint32_t)i;
            }
        }
    }

    if (matched_cnt == 0u) {
        if (opts->diag_format == CLI_DIAG_FORMAT_JSONL) {
            fputs("{\"type\":\"summary\",\"total\":0,\"passed\":0,\"failed\":0,\"timeout\":0,\"crashed\":0,\"duration_ms\":0}\n", out);
        } else {
            fputs("running 0 tests\ntest result: ok. 0 passed; 0 failed (0 ms)\n", out);
        }
        ae_free(matched);
        return 0;
    }

    CliTestResult *results = (CliTestResult *)ae_malloc(matched_cnt * sizeof(CliTestResult));
    memset(results, 0, matched_cnt * sizeof(CliTestResult));

    /* Partition work items: @expect_trap (or --isolate) = 1-per-subprocess; normal = chunked batches */
    uint32_t *normal_tidxs = (uint32_t *)ae_malloc(matched_cnt * sizeof(uint32_t));
    size_t *normal_rslots = (size_t *)ae_malloc(matched_cnt * sizeof(size_t));
    size_t normal_cnt = 0;

    CliTestWorkItem *items = (CliTestWorkItem *)ae_malloc((matched_cnt + 1u) * sizeof(CliTestWorkItem));
    size_t item_cnt = 0;

    for (size_t i = 0; i < matched_cnt; ++i) {
        uint32_t tidx = matched[i];
        const SemanticTestCase *tc = &prog->tests.data[tidx];
        if (tc->expect_trap || opts->test_isolate) {
            memset(&items[item_cnt], 0, sizeof(CliTestWorkItem));
            items[item_cnt].is_batch = false;
            items[item_cnt].single_test_idx = tidx;
            items[item_cnt].single_res_slot = i;
            item_cnt += 1u;
        } else {
            normal_tidxs[normal_cnt] = tidx;
            normal_rslots[normal_cnt] = i;
            normal_cnt += 1u;
        }
    }

    uint32_t jobs = (opts->test_jobs == 0u) ? 1u : opts->test_jobs;
    if (normal_cnt > 0u) {
        size_t chunk_sz = 128u;
        if (jobs > 1u) {
            chunk_sz = (normal_cnt + (size_t)jobs - 1u) / (size_t)jobs;
            if (chunk_sz < 1u) chunk_sz = 1u;
            if (chunk_sz > 128u) chunk_sz = 128u;
        }
        for (size_t off = 0; off < normal_cnt; off += chunk_sz) {
            size_t cnt = normal_cnt - off;
            if (cnt > chunk_sz) cnt = chunk_sz;
            memset(&items[item_cnt], 0, sizeof(CliTestWorkItem));
            items[item_cnt].is_batch = true;
            items[item_cnt].batch_test_indices = normal_tidxs + off;
            items[item_cnt].batch_res_slots = normal_rslots + off;
            items[item_cnt].batch_count = cnt;
            item_cnt += 1u;
        }
    }

    CliTestPoolCtx pctx;
    memset(&pctx, 0, sizeof(pctx));
    pctx.prog = prog;
    pctx.test_exe_path = test_exe_path;
    pctx.cwd = env->cwd;
    pctx.timeout_ms = opts->test_timeout_ms;
    pctx.items = items;
    pctx.item_count = item_cnt;
    pctx.results = results;
    pctx.next_item = 0;

    if (jobs <= 1u || item_cnt <= 1u) {
        for (size_t w = 0; w < item_cnt; ++w) {
            execute_work_item(&pctx, &items[w]);
        }
    } else {
        size_t nworkers = (size_t)jobs;
        if (nworkers > item_cnt) nworkers = item_cnt;
#ifdef _WIN32
        InitializeCriticalSection(&pctx.lock);
        HANDLE *threads = (HANDLE *)ae_malloc(nworkers * sizeof(HANDLE));
        size_t spawned_cnt = 0;
        for (size_t w = 0; w < nworkers; ++w) {
            HANDLE h = CreateThread(NULL, 0, pool_worker_win32, &pctx, 0, NULL);
            if (h != NULL) {
                threads[spawned_cnt++] = h;
            }
        }
        if (spawned_cnt == 0u) {
            pool_worker_loop(&pctx);
        } else {
            for (size_t w = 0; w < spawned_cnt; ++w) {
                WaitForSingleObject(threads[w], INFINITE);
                CloseHandle(threads[w]);
            }
        }
        ae_free(threads);
        DeleteCriticalSection(&pctx.lock);
#else
        pthread_mutex_init(&pctx.lock, NULL);
        pthread_t *threads = (pthread_t *)ae_malloc(nworkers * sizeof(pthread_t));
        size_t spawned_cnt = 0;
        for (size_t w = 0; w < nworkers; ++w) {
            if (pthread_create(&threads[spawned_cnt], NULL, pool_worker_posix, &pctx) == 0) {
                spawned_cnt += 1u;
            }
        }
        if (spawned_cnt == 0u) {
            pool_worker_loop(&pctx);
        } else {
            for (size_t w = 0; w < spawned_cnt; ++w) {
                pthread_join(threads[w], NULL);
            }
        }
        ae_free(threads);
        pthread_mutex_destroy(&pctx.lock);
#endif
    }

    uint64_t total_ms = cli_monotonic_ms() - total_t0;
    size_t n_pass = 0, n_fail = 0, n_timeout = 0, n_crash = 0;

    if (opts->diag_format == CLI_DIAG_FORMAT_TEXT) {
        fprintf(out, "running %zu %s\n", matched_cnt, matched_cnt == 1u ? "test" : "tests");
    }

    for (size_t i = 0; i < matched_cnt; ++i) {
        const CliTestResult *r = &results[i];
        const SemanticTestCase *tc = &prog->tests.data[r->test_idx];
        switch (r->status) {
        case CLI_TEST_PASS:    n_pass += 1u; break;
        case CLI_TEST_FAIL:    n_fail += 1u; break;
        case CLI_TEST_TIMEOUT: n_timeout += 1u; break;
        case CLI_TEST_CRASH:   n_crash += 1u; break;
        }

        if (opts->diag_format == CLI_DIAG_FORMAT_JSONL) {
            fputs("{\"type\":\"case\",\"name\":", out);
            write_json_escaped(out, (const char *)tc->qualified_name.data, tc->qualified_name.length);
            fprintf(out, ",\"status\":\"%s\",\"duration_ms\":%llu,\"reason\":",
                    status_name_lower(r->status), (unsigned long long)r->duration_ms);
            if (r->reason[0] != '\0') {
                write_json_escaped(out, r->reason, strlen(r->reason));
            } else {
                fputs("null", out);
            }
            fputs(",\"stdout\":", out);
            write_json_escaped(out, r->stdout_data ? r->stdout_data : "", r->stdout_len);
            fputs(",\"stderr\":", out);
            write_json_escaped(out, r->stderr_data ? r->stderr_data : "", r->stderr_len);
            fputs("}\n", out);
        } else {
            const char *c_start = "";
            const char *c_end = color ? "\x1b[0m" : "";
            if (color) {
                c_start = (r->status == CLI_TEST_PASS) ? "\x1b[32m" : "\x1b[1;31m";
            }
            fprintf(out, "test %.*s ... %s%s%s (%llu ms)\n",
                    (int)tc->qualified_name.length, (const char *)tc->qualified_name.data,
                    c_start, status_name_upper(r->status), c_end,
                    (unsigned long long)r->duration_ms);
            if (r->status != CLI_TEST_PASS) {
                if (r->reason[0] != '\0') {
                    fprintf(out, "  reason: %s\n", r->reason);
                }
                print_indented_block(out, "stderr", r->stderr_data, r->stderr_len);
                print_indented_block(out, "stdout", r->stdout_data, r->stdout_len);
            } else if (opts->test_nocapture) {
                print_indented_block(out, "stdout", r->stdout_data, r->stdout_len);
                print_indented_block(out, "stderr", r->stderr_data, r->stderr_len);
            }
        }
    }

    bool all_ok = (n_fail == 0u && n_timeout == 0u && n_crash == 0u);
    if (opts->diag_format == CLI_DIAG_FORMAT_JSONL) {
        fprintf(out,
                "{\"type\":\"summary\",\"total\":%zu,\"passed\":%zu,\"failed\":%zu,\"timeout\":%zu,\"crashed\":%zu,\"duration_ms\":%llu}\n",
                matched_cnt, n_pass, n_fail, n_timeout, n_crash, (unsigned long long)total_ms);
    } else {
        const char *c_start = color ? (all_ok ? "\x1b[32m" : "\x1b[1;31m") : "";
        const char *c_end = color ? "\x1b[0m" : "";
        fprintf(out, "\ntest result: %s%s%s. %zu passed; %zu failed",
                c_start, all_ok ? "ok" : "FAILED", c_end, n_pass, n_fail);
        if (n_timeout > 0u) fprintf(out, "; %zu timed out", n_timeout);
        if (n_crash > 0u) fprintf(out, "; %zu crashed", n_crash);
        fprintf(out, " (%llu ms)\n", (unsigned long long)total_ms);
    }

    for (size_t i = 0; i < matched_cnt; ++i) {
        ae_free(results[i].stdout_data);
        ae_free(results[i].stderr_data);
    }
    ae_free(results);
    ae_free(items);
    ae_free(normal_tidxs);
    ae_free(normal_rslots);
    ae_free(matched);
    return all_ok ? 0 : 1;
}
