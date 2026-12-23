/*
 * ext/demo - the smallest possible JHP extension.  It exists to show the
 * module ABI, how to read ini values and how to expose functions.
 *
 *   jhp.ini:  extension=jhp_demo
 *   template: <?js echo jhp_demo_greet("world"); js?>
 */
#include "jhp_ext.h"

#include <stdio.h>
#include <string.h>

static JSValue demo_greet(jhp_args *a)
{
    size_t len = 0;
    const char *who = jhp_arg_string(a, 0, &len);
    char buf[512];
    if (!who || len == 0)
        who = "world";
    snprintf(buf, sizeof(buf), "hello, %s (from jhp_demo)", who);
    return jhp_ret_string(a, buf);
}

static JSValue demo_sum(jhp_args *a)
{
    int i, n = jhp_arg_count(a);
    double sum = 0;
    for (i = 0; i < n; i++)
        sum += jhp_arg_double(a, i, 0);
    return jhp_ret_double(a, sum);
}

static JSValue demo_ini(jhp_args *a)
{
    size_t len = 0;
    const char *key = jhp_arg_string(a, 0, &len);
    char kbuf[128];
    if (!key || len == 0 || len >= sizeof(kbuf))
        return jhp_ret_null(a);
    memcpy(kbuf, key, len);
    kbuf[len] = '\0';
    return jhp_ret_string(a, jhp_ini_get(kbuf, ""));
}

static JSValue demo_version(jhp_args *a)
{
    (void)a;
    return jhp_ret_string(a, JHP_VERSION);
}

static int demo_startup(void)
{
    jhp_log(JHP_LOG_INFO, "jhp_demo: module loaded");
    return 0;
}

static const jhp_function_entry demo_functions[] = {
    { "jhp_demo_greet", demo_greet, 1 },
    { "jhp_demo_sum", demo_sum, -1 },
    { "jhp_demo_ini", demo_ini, 2 },
    { "jhp_demo_version", demo_version, 0 },
    { NULL, NULL, 0 }
};

static jhp_module demo_module = {
    JHP_MODULE_ABI,
    "jhp_demo",
    "1.0.0",
    demo_startup,
    NULL,
    NULL,
    NULL,
    demo_functions,
    { 0, 0, 0, 0 }
};

JHP_EXT_ENTRY(demo_module)
