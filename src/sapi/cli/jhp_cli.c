/*
 * jhp_cli.c - the command line SAPI.
 *
 * The same source builds jhp.exe, jhp-win.exe (GUI subsystem, silent) and
 * jhpdbg.exe (diagnostics shell), just like php.exe / php-win.exe.
 */
#include "jhp.h"
#include "jhp_phphost.h"
#include "jhp_phpext.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  include <windows.h>
#  include <direct.h>
#  define JHP_GETCWD _getcwd
#else
#  include <unistd.h>
#  define JHP_GETCWD getcwd
#endif

#if defined(JHP_CLI_GUI)
static const int g_silent = 1;
#else
static const int g_silent = 0;
#endif

/* ------------------------------------------------------------------ */
/* SAPI                                                                */
/* ------------------------------------------------------------------ */
static size_t cli_write(void *ud, const char *buf, size_t len)
{
    (void)ud;
    if (g_silent)
        return len;
    return fwrite(buf, 1, len, stdout);
}

static int cli_header(void *ud, const char *name, const char *value)
{
    (void)ud; (void)name; (void)value;
    return 1;   /* CLI has no headers */
}

static int cli_status(void *ud, int code)
{
    (void)ud; (void)code;
    return 1;
}

static int cli_flush(void *ud)
{
    (void)ud;
    if (!g_silent)
        fflush(stdout);
    return 0;
}

static jhp_sapi g_cli_sapi = { "cli", cli_write, cli_header, cli_status, cli_flush, NULL };

/* ------------------------------------------------------------------ */
/* helpers                                                             */
/* ------------------------------------------------------------------ */
static void print_version(void)
{
    printf("JHP %s (cli) (built with QuickJS, %s)\n", jhp_version(),
           jhp_is_thread_safe() ? "ts" : "nts");
    printf("Copyright (c) the JHP authors\n");
}

static void print_help(void)
{
    printf("Usage: jhp [options] [-f] <file> [--] [args...]\n"
           "       jhp [options] -r <code> [--] [args...]\n"
           "       jhp [options] -l <file>\n"
           "       jhp -m | -i | -v | -h\n\n"
           "  -f <file>        parse and execute <file>\n"
           "  -r <code>        run JavaScript <code> inside the JHP context\n"
           "  -l <file>        syntax check only\n"
           "  -c <path>        look for jhp.ini in <path>\n"
           "  -d key=value     set an ini entry (may be repeated)\n"
           "  --php-host=<dir> use PHP's own extension DLLs (dir with php8ts.dll)\n"
           "  --php-ext=<list> comma separated extensions to load, e.g. openssl,zip\n"
           "  -m               show loaded modules/extensions\n"
           "  -i               show build and ini information\n"
           "  -v               version\n"
           "  -h, --help       this help\n");
}

static void print_modules(void)
{
    int i, n = jhp_module_count();
    printf("[JHP Modules]\n\n");
    for (i = 0; i < n; i++)
        printf("%-24s %s\n", jhp_module_name(i), jhp_module_version(i));
    if (!n)
        printf("(no extension loaded - check extension_dir and extension= in jhp.ini)\n");
}

static void print_info(void)
{
    static const char *keys[] = {
        "jhp.extension_dir", "jhp.include_path", "jhp.doc_root", "jhp.error_log",
        "jhp.display_errors", "jhp.log_errors", "jhp.max_execution_time",
        "jhp.memory_limit", "jhp.default_charset", "jhp.session.save_path",
        "jhp.template.cache", "jhp.php_host.dir", "jhp.php_host.ext", NULL
    };
    int i;

    printf("JHP Version => %s\n", jhp_version());
    printf("Build => %s\n", jhp_build_id());
    printf("Thread Safety => %s\n", jhp_is_thread_safe() ? "enabled" : "disabled");
    printf("JavaScript Engine => QuickJS\n");
    printf("Loaded extensions => %d\n", jhp_module_count());
    if (jhp_phphost_active())
        printf("PHP extension host => %s (%s)\n", jhp_phphost_version(),
               jhp_ini_get("jhp.php_host.dir", ""));
    else
        printf("PHP extension host => disabled\n");
    printf("\n");
    printf("[jhp.ini]\n\n");
    for (i = 0; keys[i]; i++)
        printf("%-28s => %s\n", keys[i], jhp_ini_get(keys[i], ""));
}

static void set_env_from_process(jhp_request *r, const char *script, int argc, char **argv)
{
    char cwd[1024];
    char *abs = NULL;
    const char *pass[] = { "PATH", "HOME", "USERPROFILE", "TEMP", "TMP",
                           "OS", "COMPUTERNAME", "USERNAME", "LANG", NULL };
    int i;

    if (JHP_GETCWD(cwd, sizeof(cwd))) {
        jhp_request_set_env(r, "PWD", cwd);
        if (script && script[0] != '/' && script[0] != '\\' &&
            !(script[0] && script[1] == ':')) {
            char joined[2048];
            snprintf(joined, sizeof(joined), "%s/%s", cwd, script);
            abs = strdup(joined);
        }
    }
    jhp_request_set_env(r, "SCRIPT_FILENAME", abs ? abs : (script ? script : ""));
    jhp_request_set_env(r, "SCRIPT_NAME", script ? script : "");
    jhp_request_set_env(r, "JHP_SELF", argv && argv[0] ? argv[0] : "jhp");
    jhp_request_set_env(r, "REQUEST_METHOD", "CLI");
    jhp_request_set_env(r, "GATEWAY_INTERFACE", "CLI");
    for (i = 0; pass[i]; i++) {
        const char *v = getenv(pass[i]);
        if (v)
            jhp_request_set_env(r, pass[i], v);
    }
    free(abs);
    jhp_request_set_argv(r, argc, (const char *const *)argv);
}

/* jhp-win.exe has no console: surface fatal errors in a message box the way
   php-win does, otherwise the failure would be invisible */
#if defined(_WIN32) && defined(JHP_CLI_GUI)
static void gui_report(const char *msg)
{
    if (msg && *msg)
        MessageBoxA(NULL, msg, "JHP - Fatal error", MB_ICONERROR | MB_OK);
}
#endif

static int finish_request(jhp_request *r, int rc)
{
    int code = jhp_request_exit_code(r);
    if (code >= 0) {
        jhp_request_end(r);
        return code;
    }
    if (rc != 0 || (jhp_request_status(r) >= 400)) {
        jhp_request_end(r);
        return 255;
    }
    jhp_request_end(r);
    return 0;
}

/* ------------------------------------------------------------------ */
/* actions                                                             */
/* ------------------------------------------------------------------ */
static int run_file(const char *file, int argc, char **argv)
{
    jhp_request *r;
    int rc;

    if (!file || !*file) {
        fprintf(stderr, "jhp: no input file specified\n");
        return 1;
    }
    r = jhp_request_begin(&g_cli_sapi);
    if (!r) {
        fprintf(stderr, "jhp: unable to start request\n");
        return 1;
    }
    set_env_from_process(r, file, argc, argv);
    rc = jhp_request_execute(r, file);
    if (rc != 0 && jhp_request_error(r)) {
        if (!g_silent)
            fprintf(stderr, "jhp: %s\n", jhp_request_error(r));
#if defined(_WIN32) && defined(JHP_CLI_GUI)
        else
            gui_report(jhp_request_error(r));
#endif
    }
    return finish_request(r, rc);
}

static int run_code(const char *code, int argc, char **argv)
{
    jhp_request *r;
    int rc;

    r = jhp_request_begin(&g_cli_sapi);
    if (!r)
        return 1;
    set_env_from_process(r, "Command line code", argc, argv);
    rc = jhp_request_execute_js(r, code, "Command line code");
    if (rc != 0 && jhp_request_error(r)) {
        if (!g_silent)
            fprintf(stderr, "jhp: %s\n", jhp_request_error(r));
#if defined(_WIN32) && defined(JHP_CLI_GUI)
        else
            gui_report(jhp_request_error(r));
#endif
    }
    return finish_request(r, rc);
}

static int lint_file(const char *file)
{
    char err[2048];
    if (jhp_lint_file(file, err, sizeof(err)) != 0) {
        fprintf(stderr, "Errors parsing %s\n%s\n", file, err);
        return 254;
    }
    printf("No syntax errors detected in %s\n", file);
    return 0;
}

/* ------------------------------------------------------------------ */
/* jhpdbg                                                              */
/* ------------------------------------------------------------------ */
#if defined(JHP_CLI_DEBUGGER)
static void dbg_logger(int level, const char *msg, void *ud)
{
    static const char *n[] = { "debug", "info", "warn", "error" };
    (void)ud;
    fprintf(stderr, "[jhpdbg %s] %s\n", n[level < 0 ? 0 : (level > 3 ? 3 : level)], msg);
}

static int dbg_repl(void)
{
    jhp_request *r = jhp_request_begin(&g_cli_sapi);
    char line[4096];
    char script[2] = { 0, 0 };

    if (!r)
        return 1;
    set_env_from_process(r, "interactive", 1, (char **)&script);
    printf("JHP %s debug shell - :help for commands, :quit to leave\n", jhp_version());
    for (;;) {
        char *res;
        printf("jhp> ");
        fflush(stdout);
        if (!fgets(line, sizeof(line), stdin))
            break;
        {
            size_t l = strlen(line);
            while (l && (line[l - 1] == '\n' || line[l - 1] == '\r'))
                line[--l] = '\0';
        }
        if (!line[0])
            continue;
        if (!strcmp(line, ":quit") || !strcmp(line, ":q") || !strcmp(line, "exit()")) {
            printf("bye\n");
            break;
        }
        if (!strcmp(line, ":help")) {
            printf("  :help        this text\n"
                   "  :quit        leave\n"
                   "  :info        runtime information\n"
                   "  :modules     loaded extensions\n"
                   "  anything else is evaluated as JavaScript\n");
            continue;
        }
        if (!strcmp(line, ":info")) {
            print_info();
            continue;
        }
        if (!strcmp(line, ":modules")) {
            print_modules();
            continue;
        }
        res = jhp_request_eval_string(r, line);
        if (!res) {
            printf("!! %s\n", jhp_request_error(r));
        } else {
            printf("=> %s\n", res);
            free(res);
        }
    }
    jhp_request_end(r);
    return 0;
}
#endif

/* ------------------------------------------------------------------ */
/* main                                                                */
/* ------------------------------------------------------------------ */
static int cli_main(int argc, char **argv)
{
    const char *ini = NULL, *file = NULL, *code = NULL, *lint = NULL;
    const char *php_host = NULL, *php_ext = NULL;
    const char *php_ext_dir = NULL, *php_ext_load = NULL;
    int info = 0, modules = 0, show_version = 0, help = 0;
    int i, script_argc = 0;
    char **script_argv = NULL;
    int rc = 0;

    /* first pass: -c must be known before startup */
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-c") && i + 1 < argc) {
            ini = argv[i + 1];
            i++;
        } else if (!strncmp(argv[i], "--php-host=", 11)) {
            php_host = argv[i] + 11;
        } else if (!strncmp(argv[i], "--php-ext=", 10)) {
            php_ext = argv[i] + 10;
        } else if (!strncmp(argv[i], "--php-ext-dir=", 14)) {
            php_ext_dir = argv[i] + 14;
        } else if (!strncmp(argv[i], "--php-ext-load=", 15)) {
            php_ext_load = argv[i] + 15;
        }
    }
    jhp_startup(ini);
    if (php_ext_dir || php_ext_load) {
        /* direct loading: no PHP runtime, JHP exports the Zend ABI itself */
        char derr[512];
        const char *dir = php_ext_dir;
        if (php_ext_dir)
            jhp_ini_set("jhp.php_ext.dir", php_ext_dir);
        if (php_ext_load)
            jhp_ini_set("jhp.php_ext.ext", php_ext_load);
        if (!dir || !*dir)
            dir = jhp_ini_get("jhp.php_ext.dir", "");
        if (jhp_phpext_load_list(dir, jhp_ini_get("jhp.php_ext.ext", "")) != 0)
            fprintf(stderr, "jhp: php-ext: %s\n", jhp_phpext_error());
    }
    if (php_host || php_ext) {
        const char *d;
        char herr[512];
        if (php_host)
            jhp_ini_set("jhp.php_host.dir", php_host);
        if (php_ext)
            jhp_ini_set("jhp.php_host.ext", php_ext);
        /* jhp_startup() already read the ini; the command line is applied here */
        d = jhp_ini_get("jhp.php_host.dir", "");
        if (d && *d &&
            jhp_phphost_start(d, jhp_ini_get("jhp.php_host.ext", ""), herr,
                              sizeof herr) != 0)
            fprintf(stderr, "jhp: php-host: %s\n", herr);
    }

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--")) {
            script_argc = argc - i - 1;
            script_argv = argv + i + 1;
            break;
        } else if (!strcmp(a, "-v") || !strcmp(a, "--version")) {
            show_version = 1;
        } else if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
            help = 1;
        } else if (!strcmp(a, "-m")) {
            modules = 1;
        } else if (!strcmp(a, "-i") || !strcmp(a, "--info")) {
            info = 1;
        } else if (!strncmp(a, "--php-host=", 11) || !strncmp(a, "--php-ext=", 10) ||
                   !strncmp(a, "--php-ext-dir=", 14) || !strncmp(a, "--php-ext-load=", 15)) {
            /* already applied before the first request */
        } else if (!strcmp(a, "-c") && i + 1 < argc) {
            i++;
        } else if (!strcmp(a, "-d") && i + 1 < argc) {
            char *eq;
            i++;
            eq = strchr(argv[i], '=');
            if (eq) {
                char key[256];
                size_t klen = (size_t)(eq - argv[i]);
                if (klen >= sizeof(key))
                    klen = sizeof(key) - 1;
                memcpy(key, argv[i], klen);
                key[klen] = '\0';
                if (strncmp(key, "jhp.", 4) != 0) {
                    char full[300];
                    snprintf(full, sizeof(full), "jhp.%s", key);
                    jhp_ini_set(full, eq + 1);
                } else {
                    jhp_ini_set(key, eq + 1);
                }
            }
        } else if (!strcmp(a, "-f") && i + 1 < argc) {
            file = argv[++i];
        } else if (!strcmp(a, "-r") && i + 1 < argc) {
            code = argv[++i];
        } else if (!strcmp(a, "-l") && i + 1 < argc) {
            lint = argv[++i];
        } else if (a[0] == '-' && a[1] != '\0') {
            fprintf(stderr, "jhp: unknown option %s\n", a);
            return 1;
        } else if (!file) {
            file = a;
            if (i + 1 < argc) {
                script_argc = argc - i - 1;
                script_argv = argv + i + 1;
            }
            break;
        }
    }
    if (!script_argv) {
        script_argv = argv;
        script_argc = 1;
    }

    if (help) { print_help(); jhp_shutdown(); return 0; }
    if (show_version) { print_version(); jhp_shutdown(); return 0; }
    if (modules) { print_modules(); jhp_shutdown(); return 0; }
    if (info) { print_info(); jhp_shutdown(); return 0; }
    if (lint) { rc = lint_file(lint); jhp_shutdown(); return rc; }
    if (code) { rc = run_code(code, script_argc, script_argv); jhp_shutdown(); return rc; }
    if (file) { rc = run_file(file, script_argc, script_argv); jhp_shutdown(); return rc; }

#if defined(JHP_CLI_DEBUGGER)
    jhp_set_logger(dbg_logger, NULL);
    rc = dbg_repl();
#else
    print_help();
    rc = 1;
#endif
    jhp_shutdown();
    return rc;
}

#if defined(_WIN32) && defined(JHP_CLI_GUI)
int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR cmdLine, int nShow)
{
    (void)hInst; (void)hPrev; (void)cmdLine; (void)nShow;
    return cli_main(__argc, __argv);
}
#else
int main(int argc, char **argv)
{
    return cli_main(argc, argv);
}
#endif
