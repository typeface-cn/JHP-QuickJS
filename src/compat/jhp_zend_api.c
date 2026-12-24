/*
 * jhp_zend_api.c - errors and exceptions, ini, resources, argument parsing,
 * module registry and the call frame.  Part two of the hand-written Zend ABI.
 */
#include "jhp_zend_abi.h"
#include "jhp_zend_abi_priv.h"
#include "jhp_zend_api.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>

/* ------------------------------------------------------------------ */
/* error reporting                                                    */
/* ------------------------------------------------------------------ */

JHP_TLS char zh_exc_class[128];
JHP_TLS char zh_exc_message[2048];
JHP_TLS int  zh_exc_pending = 0;
JHP_TLS zend_execute_data *zh_current_call = NULL;

int         jhp_zext_exception_pending(void) { return zh_exc_pending; }
const char *jhp_zext_exception_class(void)   { return zh_exc_class; }
const char *jhp_zext_exception_message(void) { return zh_exc_message; }
void        jhp_zext_exception_clear(void)   { zh_exc_pending = 0; zh_exc_class[0] = 0; zh_exc_message[0] = 0; }
void        jhp_zext_set_current_call(zend_execute_data *f) { zh_current_call = f; }
zend_execute_data *jhp_zext_get_current_call(void) { return zh_current_call; }

void jhp_zext_log(const char *level, const char *fmt, ...)
{
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    /* Warnings and notices go to the extension output stream so the JS side
       can surface them like any other PHP diagnostic. */
    jhp_zext_out_write("[", 1);
    jhp_zext_out_write(level, strlen(level));
    jhp_zext_out_write("] ", 2);
    jhp_zext_out_write(buf, strlen(buf));
    jhp_zext_out_write("\n", 1);
    fprintf(stderr, "JHP PHP %s: %s\n", level, buf);
}

/* dummy class entries: only identity matters to us */
struct _zend_class_entry {
    uint32_t    magic;
    const char *name;
};

#define CE_MAGIC 0x5a656e64u
static zend_class_entry ce_throwable_s = { CE_MAGIC, "Throwable" };
static zend_class_entry ce_exception_s = { CE_MAGIC, "Exception" };
static zend_class_entry ce_error_s     = { CE_MAGIC, "Error" };
static zend_class_entry ce_type_s      = { CE_MAGIC, "TypeError" };
static zend_class_entry ce_value_s     = { CE_MAGIC, "ValueError" };
static zend_class_entry ce_argcount_s  = { CE_MAGIC, "ArgumentCountError" };
static zend_class_entry ce_arithmetic_s = { CE_MAGIC, "ArithmeticError" };
static zend_class_entry ce_stdclass_s  = { CE_MAGIC, "stdClass" };

JHP_API zend_class_entry *zend_ce_throwable = &ce_throwable_s;
JHP_API zend_class_entry *zend_ce_exception = &ce_exception_s;
JHP_API zend_class_entry *zend_ce_error = &ce_error_s;
JHP_API zend_class_entry *zend_ce_type_error = &ce_type_s;
JHP_API zend_class_entry *zend_ce_value_error = &ce_value_s;
JHP_API zend_class_entry *zend_ce_argument_count_error = &ce_argcount_s;
JHP_API zend_class_entry *zend_ce_arithmetic_error = &ce_arithmetic_s;
JHP_API zend_class_entry *zend_ce_stdClass = &ce_stdclass_s;
JHP_API zend_class_entry *zend_standard_class_def = &ce_stdclass_s;

JHP_API zend_result ZHP_FASTCALL instanceof_function_slow(zend_class_entry *ce1, zend_class_entry *ce2)
{
    if (ce1 == ce2) return 1;
    if (!ce1 || !ce2) return 0;
    /* our class entries are flat stand-ins: compare names, and treat every
       error class as an Exception for the "catch (Exception)" style checks */
    if (strcmp(ce1->name, ce2->name) == 0) return 1;
    if (strcmp(ce2->name, "Throwable") == 0) {
        const char *n = ce1->name;
        if (!strcmp(n, "Exception") || !strcmp(n, "Error") || !strcmp(n, "TypeError") ||
            !strcmp(n, "ValueError") || !strcmp(n, "ArgumentCountError") ||
            !strcmp(n, "ArithmeticError")) return 1;
    }
    if (strcmp(ce2->name, "Exception") == 0 && strcmp(ce1->name, "Error") != 0 &&
        strcmp(ce1->name, "TypeError") != 0 && strcmp(ce1->name, "ValueError") != 0) return 1;
    return 0;
}

static void zh_throw(const char *cls, const char *msg)
{
    snprintf(zh_exc_class, sizeof(zh_exc_class), "%s", cls);
    snprintf(zh_exc_message, sizeof(zh_exc_message), "%s", msg);
    zh_exc_pending = 1;
}

JHP_API void ZHP_FASTCALL zend_throw_exception(zend_class_entry *ce, const char *message, zend_long code)
{
    (void)code;
    zh_throw(ce ? ce->name : "Exception", message ? message : "");
}

JHP_API void ZHP_FASTCALL zend_throw_exception_internal(zval *exception)
{
    (void)exception;
    zh_throw("Exception", "exception");
}

JHP_API void ZHP_FASTCALL zend_clear_exception(void)
{
    jhp_zext_exception_clear();
}

JHP_API zend_result ZHP_FASTCALL zend_throw_exception_ex(zend_class_entry *ce, zend_long code,
                                                         const char *format, ...)
{
    char buf[1024];
    va_list ap;
    (void)code;
    va_start(ap, format);
    vsnprintf(buf, sizeof(buf), format, ap);
    va_end(ap);
    zh_throw(ce ? ce->name : "Exception", buf);
    return SUCCESS;
}

JHP_API void ZHP_FASTCALL zend_throw_error(zend_class_entry *ce, const char *format, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, format);
    vsnprintf(buf, sizeof(buf), format, ap);
    va_end(ap);
    zh_throw(ce ? ce->name : "Error", buf);
}

JHP_API void ZHP_FASTCALL zend_type_error(const char *format, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, format);
    vsnprintf(buf, sizeof(buf), format, ap);
    va_end(ap);
    zh_throw("TypeError", buf);
}

JHP_API void ZHP_FASTCALL zend_value_error(const char *format, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, format);
    vsnprintf(buf, sizeof(buf), format, ap);
    va_end(ap);
    zh_throw("ValueError", buf);
}

JHP_API void ZHP_FASTCALL zend_argument_type_error(uint32_t arg_num, const char *format, ...)
{
    char buf[1024];
    char msg[1200];
    va_list ap;
    va_start(ap, format);
    vsnprintf(buf, sizeof(buf), format, ap);
    va_end(ap);
    snprintf(msg, sizeof(msg), "Argument #%u %s", (unsigned)arg_num, buf);
    zh_throw("TypeError", msg);
}

JHP_API void ZHP_FASTCALL zend_argument_value_error(uint32_t arg_num, const char *format, ...)
{
    char buf[1024];
    char msg[1200];
    va_list ap;
    va_start(ap, format);
    vsnprintf(buf, sizeof(buf), format, ap);
    va_end(ap);
    snprintf(msg, sizeof(msg), "Argument #%u %s", (unsigned)arg_num, buf);
    zh_throw("ValueError", msg);
}

JHP_API void ZHP_FASTCALL zend_argument_error(zend_class_entry *ce, uint32_t arg_num, const char *format, ...)
{
    char buf[1024];
    char msg[1200];
    va_list ap;
    va_start(ap, format);
    vsnprintf(buf, sizeof(buf), format, ap);
    va_end(ap);
    snprintf(msg, sizeof(msg), "Argument #%u %s", (unsigned)arg_num, buf);
    zh_throw(ce ? ce->name : "Error", msg);
}

JHP_API void ZHP_FASTCALL zend_argument_error_variadic(zend_class_entry *ce, uint32_t arg_num, const char *format, ...)
{
    char buf[1024];
    char msg[1200];
    va_list ap;
    va_start(ap, format);
    vsnprintf(buf, sizeof(buf), format, ap);
    va_end(ap);
    snprintf(msg, sizeof(msg), "Argument #%u %s", (unsigned)arg_num, buf);
    zh_throw(ce ? ce->name : "Error", msg);
}

JHP_API void ZHP_FASTCALL zend_argument_must_not_be_empty_error(uint32_t arg_num)
{
    char msg[128];
    snprintf(msg, sizeof(msg), "Argument #%u cannot be empty", (unsigned)arg_num);
    zh_throw("ValueError", msg);
}

JHP_API void ZHP_FASTCALL zend_wrong_parameters_count_error(int min_num_args, int max_num_args)
{
    char msg[256];
    if (min_num_args == max_num_args) {
        snprintf(msg, sizeof(msg), "expects exactly %d argument%s, %d given",
                 min_num_args, min_num_args == 1 ? "" : "s", min_num_args);
    } else {
        snprintf(msg, sizeof(msg), "expects at least %d argument%s, %d given",
                 min_num_args, min_num_args == 1 ? "" : "s", min_num_args);
    }
    (void)max_num_args;
    zh_throw("ArgumentCountError", msg);
}

JHP_API void ZHP_FASTCALL zend_wrong_parameters_none_error(void)
{
    zh_throw("ArgumentCountError", "expects exactly 0 arguments, 1 given");
}

/* error codes of the public helper; the exact numeric values follow php-src */
enum {
    ZPP_ERROR_WRONG_ARG = 6,
    ZPP_ERROR_WRONG_ARGS,
    ZPP_ERROR_WRONG_COUNT,
    ZPP_ERROR_EXPECTED_ARRAY,
    ZPP_ERROR_EXPECTED_OBJECT,
    ZPP_ERROR_FAILURE
};

JHP_API void ZHP_FASTCALL zend_wrong_parameter_error(int error_code, int arg_num,
                                                     const char *type, ...)
{
    char msg[512];
    va_list ap;
    va_start(ap, type);
    switch (error_code) {
    case ZPP_ERROR_WRONG_ARG: {
        const char *given = va_arg(ap, const char *);
        snprintf(msg, sizeof(msg), "Argument #%d must be of type %s, %s given",
                 arg_num, type ? type : "mixed", given ? given : "unknown");
        break;
    }
    case ZPP_ERROR_EXPECTED_ARRAY:
        snprintf(msg, sizeof(msg), "Argument #%d must be of type array, %s given",
                 arg_num, type ? type : "unknown");
        break;
    case ZPP_ERROR_EXPECTED_OBJECT:
        snprintf(msg, sizeof(msg), "Argument #%d must be of type object, %s given",
                 arg_num, type ? type : "unknown");
        break;
    default:
        snprintf(msg, sizeof(msg), "Argument #%d has an invalid type", arg_num);
        break;
    }
    va_end(ap);
    zh_throw("TypeError", msg);
}

JHP_API void ZHP_FASTCALL zend_error(int type, const char *format, ...)
{
    char buf[2048];
    const char *level = "Warning";
    va_list ap;
    va_start(ap, format);
    vsnprintf(buf, sizeof(buf), format, ap);
    va_end(ap);
    switch (type) {
    case 1: level = "Error"; break;            /* E_ERROR */
    case 2: level = "Warning"; break;          /* E_WARNING */
    case 4: level = "Parse error"; break;      /* E_PARSE */
    case 8: level = "Notice"; break;           /* E_NOTICE */
    case 16: level = "Core error"; break;      /* E_CORE_ERROR */
    case 32: level = "Core warning"; break;    /* E_CORE_WARNING */
    case 64: level = "Compile error"; break;   /* E_COMPILE_ERROR */
    case 128: level = "Compile warning"; break;/* E_COMPILE_WARNING */
    case 256: level = "User error"; break;     /* E_USER_ERROR */
    case 512: level = "User warning"; break;   /* E_USER_WARNING */
    case 1024: level = "User notice"; break;   /* E_USER_NOTICE */
    case 2048: level = "Strict standards"; break;
    case 8192: level = "Deprecated"; break;    /* E_DEPRECATED */
    case 16384: level = "User deprecated"; break;
    default: break;
    }
    jhp_zext_log(level, "%s", buf);
    if (type == 1 || type == 4 || type == 16 || type == 64 || type == 256) {
        zh_throw("Error", buf);
    }
}

JHP_API void ZHP_FASTCALL zend_error_noreturn(int type, const char *format, ...)
{
    char buf[2048];
    va_list ap;
    va_start(ap, format);
    vsnprintf(buf, sizeof(buf), format, ap);
    va_end(ap);
    jhp_zext_log("Error", "%s", buf);
    zh_throw("Error", buf);
    /* php-src would longjmp out of the request; the caller must not use the
       return value, so leave the pending exception for the loader to pick up */
    (void)type;
}

JHP_API void ZHP_FASTCALL php_error_docref(const char *docref, int type, const char *format, ...)
{
    char buf[2048];
    va_list ap;
    va_start(ap, format);
    vsnprintf(buf, sizeof(buf), format, ap);
    va_end(ap);
    (void)docref;
    if (type == 1 || type == 16) {
        jhp_zext_log("Error", "%s", buf);
        zh_throw("Error", buf);
    } else if (type == 2 || type == 32) {
        jhp_zext_log("Warning", "%s", buf);
    } else {
        jhp_zext_log("Notice", "%s", buf);
    }
}

JHP_API void ZHP_FASTCALL php_verror(const char *docref, const char *params, int type,
                                     const char *format, va_list args)
{
    char buf[2048];
    (void)docref; (void)params;
    vsnprintf(buf, sizeof(buf), format, args);
    if (type == 2 || type == 32) jhp_zext_log("Warning", "%s", buf);
    else if (type == 1 || type == 16) { jhp_zext_log("Error", "%s", buf); zh_throw("Error", buf); }
    else jhp_zext_log("Notice", "%s", buf);
}

JHP_API void ZHP_FASTCALL php_error_docref0(const char *docref, int type, const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    php_verror(docref, NULL, type, format, ap);
    va_end(ap);
}

void jhp_zext_type_error(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    zh_throw("TypeError", buf);
}

void jhp_zext_raise(const char *class_name, const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    zh_throw(class_name, buf);
}

/* ------------------------------------------------------------------ */
/* globals php exposes as data                                        */
/* ------------------------------------------------------------------ */

static zend_string zh_empty_string_s;
JHP_API zend_string *zend_empty_string = &zh_empty_string_s;
static zend_array zh_empty_array_s;
JHP_API zend_array *zend_empty_array = &zh_empty_array_s;
JHP_API zend_string *zend_one_char_string[256];
JHP_API int module_number = 0;
JHP_API HashTable module_registry;
JHP_API int module_registry_ready = 0;

/* sapi_module: a zeroed block whose first field (name) is set. Extensions that
   import it (mbstring) only read .name in the paths we support. */
static char zh_sapi_module[512];

void jhp_zext_init_globals(void)
{
    size_t i;
    zh_empty_string_s.gc.refcount = 1;
    zh_empty_string_s.gc.u.v.type = IS_STRING;
    zh_empty_string_s.gc.u.v.flags = IS_STR_INTERNED | IS_STR_PERMANENT;
    zh_empty_string_s.len = 0;
    zh_empty_string_s.h = 0;
    zh_empty_string_s.val[0] = '\0';

    zh_empty_array_s.gc.refcount = 1;
    zh_empty_array_s.gc.u.v.type = IS_ARRAY;
    zh_empty_array_s.gc.u.v.flags = IS_ARRAY_IMMUTABLE | GC_NOT_COLLECTABLE;
    zh_empty_array_s.nTableMask = 0;
    zh_empty_array_s.nNumUsed = 0;
    zh_empty_array_s.nNumOfElements = 0;
    zh_empty_array_s.nTableSize = 0;
    zh_empty_array_s.arData = NULL;

    for (i = 0; i < 256; i++) {
        char c = (char)i;
        zend_string *s = zend_string_init(&c, 1, 1);
        s->gc.u.v.flags |= IS_STR_INTERNED | IS_STR_PERMANENT;
        zend_one_char_string[i] = s;
    }

    *(const char **)zh_sapi_module = "jhp";

    if (!module_registry_ready) {
        zend_hash_init(&module_registry, 8, NULL, NULL, 1);
        module_registry_ready = 1;
    }
}

/* `sapi_module` is imported as a data symbol holding the struct *itself*, not
   a pointer to it, so the exported object must be the block.  Extensions that
   import it (mbstring) only read the leading name field in our paths. */
JHP_API char sapi_module[512];

JHP_API zend_string *ZHP_FASTCALL get_active_function_name(void)
{
    if (zh_current_call && zh_current_call->func && zh_current_call->func->common.function_name)
        return zh_current_call->func->common.function_name;
    return zend_empty_string;
}

JHP_API zend_string *ZHP_FASTCALL zend_active_function_ex(int *error)
{
    if (error) *error = 0;
    return get_active_function_name();
}

JHP_API zend_execute_data *ZHP_FASTCALL zend_get_executed_frame(void)
{
    return zh_current_call;
}

/* ------------------------------------------------------------------ */
/* ini                                                                */
/* ------------------------------------------------------------------ */

static HashTable zh_ini_table;
static int zh_ini_ready = 0;

static void zh_ini_ensure(void)
{
    if (!zh_ini_ready) {
        zend_hash_init(&zh_ini_table, 32, NULL, NULL, 1);
        zh_ini_ready = 1;
    }
}

JHP_API zend_result ZHP_FASTCALL zend_register_ini_entries_ex(const zend_ini_entry_def *def,
                                                             int module_number_, int module_type)
{
    zh_ini_ensure();
    for (; def && def->name; def++) {
        zend_ini_entry *e;
        zval *existing = zend_hash_str_find(&zh_ini_table, def->name, strlen(def->name));
        if (existing) {          /* already registered: nothing to do */
            continue;
        }
        e = (zend_ini_entry *)_ecalloc(1, sizeof(zend_ini_entry));
        e->name = zend_string_init(def->name, strlen(def->name), 1);
        e->on_modify = def->on_modify;
        e->mh_arg1 = def->mh_arg1;
        e->mh_arg2 = def->mh_arg2;
        e->mh_arg3 = def->mh_arg3;
        e->value = zend_string_init(def->value ? def->value : "", def->value ? strlen(def->value) : 0, 1);
        e->orig_value = e->value;
        e->displayer = def->displayer;
        e->module_number = module_number_;
        e->modifiable = def->modifiable;
        e->orig_modifiable = def->modifiable;
        e->def = def;
        {
            zval z;
            ZVAL_PTR(&z, e);
            zend_hash_str_update(&zh_ini_table, def->name, strlen(def->name), &z);
        }
        /* run the handler so the extension's globals pick up the value */
        if (e->on_modify) {
            int (*mh)(zend_ini_entry *, zend_string *, void *, void *, void *, int) =
                (int (*)(zend_ini_entry *, zend_string *, void *, void *, void *, int))e->on_modify;
            mh(e, e->value, e->mh_arg1, e->mh_arg2, e->mh_arg3, 1 /* PHP_INI_STAGE_STARTUP */);
        }
        (void)module_type;
    }
    return SUCCESS;
}

JHP_API zend_result ZHP_FASTCALL zend_register_ini_entries(const zend_ini_entry_def *def, int module_number_)
{
    return zend_register_ini_entries_ex(def, module_number_, 0);
}

JHP_API void ZHP_FASTCALL zend_unregister_ini_entries_ex(int module_number_, int module_type)
{
    uint32_t i;
    (void)module_type;
    if (!zh_ini_ready) return;
    for (i = 0; i < zh_ini_table.nNumUsed; i++) {
        Bucket *b = &zh_ini_table.arData[i];
        if (Z_TYPE(b->val) == IS_UNDEF) continue;
        {
            zend_ini_entry *e = (zend_ini_entry *)Z_PTR(b->val);
            if (e && e->module_number == module_number_) {
                zend_string_release(e->name);
                if (e->orig_value && e->orig_value != e->value) zend_string_release(e->orig_value);
                if (e->value) zend_string_release(e->value);
                _efree(e);
                ZVAL_UNDEF(&b->val);
            }
        }
    }
}

JHP_API void ZHP_FASTCALL zend_unregister_ini_entries(int module_number_)
{
    zend_unregister_ini_entries_ex(module_number_, 0);
}

JHP_API zend_string *ZHP_FASTCALL zend_ini_str_ex(const char *name, size_t name_length, bool persistent)
{
    zval *v;
    zend_ini_entry *e;
    (void)persistent;
    if (!zh_ini_ready) return NULL;
    v = zend_hash_str_find(&zh_ini_table, name, name_length);
    if (!v) return NULL;
    e = (zend_ini_entry *)Z_PTR_P(v);
    return e ? e->value : NULL;
}

JHP_API zend_string *ZHP_FASTCALL zend_ini_str(const char *name, bool persistent)
{
    return zend_ini_str_ex(name, strlen(name), persistent);
}

JHP_API zend_long ZHP_FASTCALL zend_ini_long(const char *name, size_t name_length, int orig)
{
    zend_string *s = zend_ini_str_ex(name, name_length, 0);
    (void)orig;
    return s ? (zend_long)strtoll(s->val, NULL, 10) : 0;
}

JHP_API double ZHP_FASTCALL zend_ini_double(const char *name, size_t name_length, int orig)
{
    zend_string *s = zend_ini_str_ex(name, name_length, 0);
    (void)orig;
    return s ? strtod(s->val, NULL) : 0.0;
}

JHP_API zend_result ZHP_FASTCALL zend_alter_ini_entry(zend_string *name, zend_string *new_value,
                                                     int modify_type, int stage)
{
    zval *v;
    zend_ini_entry *e;
    (void)modify_type;
    if (!zh_ini_ready) return FAILURE;
    v = zend_hash_find(&zh_ini_table, name);
    if (!v) return FAILURE;
    e = (zend_ini_entry *)Z_PTR_P(v);
    if (!e) return FAILURE;
    if (e->on_modify) {
        int (*mh)(zend_ini_entry *, zend_string *, void *, void *, void *, int) =
            (int (*)(zend_ini_entry *, zend_string *, void *, void *, void *, int))e->on_modify;
        mh(e, new_value, e->mh_arg1, e->mh_arg2, e->mh_arg3, stage);
    }
    if (e->value) zend_string_release(e->value);
    e->value = zend_string_copy(new_value);
    return SUCCESS;
}

JHP_API zend_result ZHP_FASTCALL zend_alter_ini_entry_chars(zend_string *name, const char *value,
                                                           size_t value_length, int modify_type, int stage)
{
    zend_string *v = zend_string_init(value, value_length, 0);
    zend_result r = zend_alter_ini_entry(name, v, modify_type, stage);
    zend_string_release(v);
    return r;
}

JHP_API void ZHP_FASTCALL display_ini_entries(zend_module_entry *module)
{
    uint32_t i;
    (void)module;
    if (!zh_ini_ready) return;
    for (i = 0; i < zh_ini_table.nNumUsed; i++) {
        Bucket *b = &zh_ini_table.arData[i];
        zend_ini_entry *e;
        if (Z_TYPE(b->val) == IS_UNDEF) continue;
        e = (zend_ini_entry *)Z_PTR(b->val);
        if (!e) continue;
        php_printf("%s => %s\n", e->name->val, e->value ? e->value->val : "");
    }
}

JHP_API int ZHP_FASTCALL zend_ini_boolean_displayer_cb(zend_ini_entry *entry, int type)
{
    (void)type;
    if (entry && entry->value) php_printf("%s", entry->value->val);
    return 0;
}

JHP_API int ZHP_FASTCALL zend_ini_long_displayer_cb(zend_ini_entry *entry, int type)
{
    return zend_ini_boolean_displayer_cb(entry, type);
}

JHP_API int ZHP_FASTCALL zend_ini_string_displayer_cb(zend_ini_entry *entry, int type)
{
    return zend_ini_boolean_displayer_cb(entry, type);
}

/* ------------------------------------------------------------------ */
/* resources                                                          */
/* ------------------------------------------------------------------ */

typedef struct {
    int          type;
    void        *ptr;
    void       (*dtor)(zend_resource *);
    const char  *name;
} zh_rsrc_type_t;

#define ZH_MAX_RSRC_TYPES 64
static zh_rsrc_type_t zh_rsrc_types[ZH_MAX_RSRC_TYPES];
static int zh_rsrc_next_type = 1;

static HashTable zh_rsrc_table;   /* handle -> zend_resource* */
static int zh_rsrc_ready = 0;
static int zh_rsrc_next_handle = 1;

JHP_API int ZHP_FASTCALL zend_register_list_destructors_ex(void (*ld)(zend_resource *),
                                                          void (*pld)(zend_resource *),
                                                          const char *name, int module_number_)
{
    int id;
    (void)module_number_;
    if (zh_rsrc_next_type >= ZH_MAX_RSRC_TYPES) return 0;
    id = zh_rsrc_next_type++;
    zh_rsrc_types[id].type = id;
    zh_rsrc_types[id].ptr = NULL;
    zh_rsrc_types[id].dtor = ld ? ld : pld;
    zh_rsrc_types[id].name = name;
    return id;
}

JHP_API int ZHP_FASTCALL zend_register_list_destructors(const void *ld, const void *pld, const char *name, int module_number_)
{
    return zend_register_list_destructors_ex((void (*)(zend_resource *))ld,
                                             (void (*)(zend_resource *))pld, name, module_number_);
}

static void zh_rsrc_ensure(void)
{
    if (!zh_rsrc_ready) {
        zend_hash_init(&zh_rsrc_table, 16, NULL, NULL, 1);
        zh_rsrc_ready = 1;
    }
}

JHP_API zend_resource *ZHP_FASTCALL zend_register_resource(void *rsrc_pointer, int rsrc_type)
{
    zend_resource *r = (zend_resource *)_ecalloc(1, sizeof(zend_resource));
    zval z;
    zh_rsrc_ensure();
    r->gc.refcount = 1;
    r->gc.u.v.type = IS_RESOURCE;
    r->handle = zh_rsrc_next_handle++;
    r->type = rsrc_type;
    r->ptr = rsrc_pointer;
    ZVAL_RES(&z, r);
    zend_hash_index_update(&zh_rsrc_table, (zend_ulong)r->handle, &z);
    return r;
}

JHP_API zend_resource *ZHP_FASTCALL zend_list_insert(void *ptr, int type)
{
    return zend_register_resource(ptr, type);
}

/* turn a resource handle back into a zval (JS keeps resources as {type,id}) */
JHP_API int jhp_zext_resource_zval(zend_long handle, zval *out)
{
    zval *v;
    if (!zh_rsrc_ready) return -1;
    v = zend_hash_index_find(&zh_rsrc_table, (zend_ulong)handle);
    if (!v || Z_TYPE_P(v) != IS_RESOURCE) return -1;
    ZVAL_COPY(out, v);
    return 0;
}

JHP_API void *ZHP_FASTCALL zend_fetch_resource_ex(zval *res, const char *resource_type_name, int resource_type)
{
    zend_resource *r;
    if (!res || Z_TYPE_P(res) != IS_RESOURCE) {
        if (resource_type_name) jhp_zext_log("Warning", "supplied resource is not a valid %s resource", resource_type_name);
        return NULL;
    }
    r = Z_RES_P(res);
    if (!r) return NULL;
    if (resource_type >= 0 && r->type != resource_type) {
        if (resource_type_name) jhp_zext_log("Warning", "supplied resource is not a valid %s resource", resource_type_name);
        return NULL;
    }
    return r->ptr;
}

/* php's macro form: (void) zend_fetch_resource2(zv, name, t1, t2) */
JHP_API void *ZHP_FASTCALL zend_fetch_resource2(zval *res, const char *resource_type_name,
                                               int resource_type1, int resource_type2)
{
    zend_resource *r;
    if (!res || Z_TYPE_P(res) != IS_RESOURCE) {
        if (resource_type_name) jhp_zext_log("Warning", "supplied resource is not a valid %s resource", resource_type_name);
        return NULL;
    }
    r = Z_RES_P(res);
    if (!r) return NULL;
    if (r->type == resource_type1 || r->type == resource_type2) return r->ptr;
    if (resource_type_name) jhp_zext_log("Warning", "supplied resource is not a valid %s resource", resource_type_name);
    return NULL;
}

JHP_API void *ZHP_FASTCALL zend_fetch_resource(zval *res, const char *resource_type_name, int resource_type)
{
    return zend_fetch_resource_ex(res, resource_type_name, resource_type);
}

JHP_API int ZHP_FASTCALL zend_list_delete(zend_resource *res)
{
    if (!res) return FAILURE;
    if (--res->gc.refcount > 0) return SUCCESS;
    if (res->type > 0 && res->type < ZH_MAX_RSRC_TYPES && zh_rsrc_types[res->type].dtor) {
        zh_rsrc_types[res->type].dtor(res);
    }
    if (zh_rsrc_ready) {
        zval *v = zend_hash_index_find(&zh_rsrc_table, (zend_ulong)res->handle);
        if (v) {
            ZVAL_UNDEF(v);
            zh_rsrc_table.nNumOfElements--;
        }
    }
    _efree(res);
    return SUCCESS;
}

JHP_API int ZHP_FASTCALL zend_list_close(zend_resource *res)
{
    return zend_list_delete(res);
}

JHP_API void *ZHP_FASTCALL zend_fetch_resource2_ex(zval *res, const char *name, int t1, int t2)
{
    return zend_fetch_resource2(res, name, t1, t2);
}

/* ------------------------------------------------------------------ */
/* argument parsing                                                   */
/* ------------------------------------------------------------------ */

#define ZPP_FAILED() do { return FAILURE; } while (0)

static int zh_arg_type_ok(int expected, zval *arg)
{
    switch (expected) {
    case IS_LONG:   return Z_TYPE_P(arg) == IS_LONG || Z_TYPE_P(arg) == IS_DOUBLE ||
                           Z_TYPE_P(arg) == IS_TRUE || Z_TYPE_P(arg) == IS_FALSE || Z_TYPE_P(arg) == IS_NULL;
    case IS_STRING: return Z_TYPE_P(arg) == IS_STRING;
    default:        return Z_TYPE_P(arg) == expected;
    }
}

/* Real Zend API: zend_parse_parameters(num_args, type_spec, ...) */
JHP_API int ZHP_FASTCALL zend_parse_parameters(uint32_t num_args, const char *type_spec, ...)
{
    va_list ap;
    const char *spec = type_spec;
    uint32_t arg_num = 1;
    int min_args = 0;
    int optional = 0;
    int allow_null = 0;
    int silent = 0;
    zend_execute_data *call = zh_current_call;
    uint32_t given = call ? ZEND_CALL_NUM_ARGS(call) : 0;

    (void)num_args;

    /* count the mandatory prefix to validate the call early */
    {
        const char *p = spec;
        while (*p && *p != '|') {
            if (*p != '!' && *p != '/' && *p != '+' && *p != '*' && *p != '~') min_args++;
            p++;
        }
    }
    if ((int)given < min_args) {
        zend_wrong_parameters_count_error(min_args, 0);
        return FAILURE;
    }

    va_start(ap, type_spec);
    while (*spec) {
        char c = *spec;
        if (c == '|') { optional = 1; spec++; continue; }
        if (c == '!') { allow_null = 1; spec++; continue; }
        if (c == '/' || c == '+' || c == '*') { spec++; continue; }  /* separators */
        if (c == '~') { silent = 1; spec++; continue; }

        {
            zval *arg = NULL;
            int is_null = 0;
            if (arg_num <= given) arg = ZEND_CALL_ARG(call, arg_num);
            if (!arg || Z_TYPE_P(arg) == IS_UNDEF) {
                if (optional) { va_end(ap); return SUCCESS; }
                zend_wrong_parameters_count_error(min_args, 0);
                va_end(ap);
                return FAILURE;
            }
            if (Z_TYPE_P(arg) == IS_REFERENCE) arg = &Z_REF_P(arg)->val;
            is_null = (Z_TYPE_P(arg) == IS_NULL);
            if (is_null && allow_null) {
                /* php zero-fills the outputs; the caller sees NULL */
                switch (c) {
                case 's': case 'p': case 'P': { char **sp = va_arg(ap, char **); size_t *lp = va_arg(ap, size_t *); if (sp) *sp = NULL; if (lp) *lp = 0; break; }
                case 'l': case 'L': { zend_long *lp = va_arg(ap, zend_long *); if (lp) *lp = 0; break; }
                case 'd': { double *dp = va_arg(ap, double *); if (dp) *dp = 0; break; }
                case 'b': { bool *bp = va_arg(ap, bool *); if (bp) *bp = 0; break; }
                case 'S': { zend_string **zp = va_arg(ap, zend_string **); if (zp) *zp = NULL; break; }
                case 'z': case 'a': case 'A': case 'o': case 'O': case 'r': case 'C': {
                    void **pp = va_arg(ap, void **);
                    if (pp) *pp = NULL;
                    if (c == 'O') { void *ce = va_arg(ap, void *); (void)ce; }
                    break;
                }
                default: break;
                }
                allow_null = 0;
                arg_num++;
                spec++;
                continue;
            }

            switch (c) {
            case 'l': case 'L': {
                zend_long *lp = va_arg(ap, zend_long *);
                zend_long v;
                if (!zval_try_get_long(arg, &v)) {
                    if (!silent) zend_wrong_parameter_error(ZPP_ERROR_WRONG_ARG, (int)arg_num, "int", zend_zval_type_name(arg));
                    va_end(ap);
                    return FAILURE;
                }
                if (lp) *lp = v;
                break;
            }
            case 'd': {
                double *dp = va_arg(ap, double *);
                if (!(zh_arg_type_ok(IS_LONG, arg) || Z_TYPE_P(arg) == IS_STRING)) {
                    if (!silent) zend_wrong_parameter_error(ZPP_ERROR_WRONG_ARG, (int)arg_num, "float", zend_zval_type_name(arg));
                    va_end(ap);
                    return FAILURE;
                }
                if (dp) *dp = jhp_zext_zval_to_double(arg);
                break;
            }
            case 'b': {
                bool *bp = va_arg(ap, bool *);
                if (!zh_arg_type_ok(IS_LONG, arg) && Z_TYPE_P(arg) != IS_STRING) {
                    if (!silent) zend_wrong_parameter_error(ZPP_ERROR_WRONG_ARG, (int)arg_num, "bool", zend_zval_type_name(arg));
                    va_end(ap);
                    return FAILURE;
                }
                if (bp) *bp = zend_is_true(arg) != 0;
                break;
            }
            case 's': {
                char **sp = va_arg(ap, char **);
                size_t *lp = va_arg(ap, size_t *);
                if (Z_TYPE_P(arg) != IS_STRING) {
                    if (Z_TYPE_P(arg) == IS_TRUE || Z_TYPE_P(arg) == IS_FALSE ||
                        Z_TYPE_P(arg) == IS_LONG || Z_TYPE_P(arg) == IS_DOUBLE) {
                        _convert_to_string(arg);
                    } else {
                        if (!silent) zend_wrong_parameter_error(ZPP_ERROR_WRONG_ARG, (int)arg_num, "string", zend_zval_type_name(arg));
                        va_end(ap);
                        return FAILURE;
                    }
                }
                if (sp) *sp = Z_STRVAL_P(arg);
                if (lp) *lp = Z_STRLEN_P(arg);
                break;
            }
            case 'p': case 'P': {
                char **sp = va_arg(ap, char **);
                size_t *lp = va_arg(ap, size_t *);
                if (Z_TYPE_P(arg) != IS_STRING) {
                    if (!silent) zend_wrong_parameter_error(ZPP_ERROR_WRONG_ARG, (int)arg_num, "string", zend_zval_type_name(arg));
                    va_end(ap);
                    return FAILURE;
                }
                if (sp) *sp = Z_STRVAL_P(arg);
                if (lp) *lp = Z_STRLEN_P(arg);
                break;
            }
            case 'S': {
                zend_string **zp = va_arg(ap, zend_string **);
                if (Z_TYPE_P(arg) != IS_STRING) {
                    if (!silent) zend_wrong_parameter_error(ZPP_ERROR_WRONG_ARG, (int)arg_num, "string", zend_zval_type_name(arg));
                    va_end(ap);
                    return FAILURE;
                }
                if (zp) *zp = Z_STR_P(arg);
                break;
            }
            case 'z': case 'Z': {
                zval **zp = va_arg(ap, zval **);
                if (zp) *zp = arg;
                break;
            }
            case 'a': case 'A': case 'h': case 'H': {
                void **pp = va_arg(ap, void **);
                if (Z_TYPE_P(arg) != IS_ARRAY) {
                    if (!silent) zend_wrong_parameter_error(ZPP_ERROR_EXPECTED_ARRAY, (int)arg_num, zend_zval_type_name(arg));
                    va_end(ap);
                    return FAILURE;
                }
                if (pp) *pp = (c == 'h' || c == 'H') ? (void *)Z_ARRVAL_P(arg) : (void *)arg;
                if (c == 'a' || c == 'h') {
                    /* 'a' yields zval**, 'h' yields HashTable*: fix up */
                    if (pp) *pp = (c == 'h') ? (void *)Z_ARRVAL_P(arg) : (void *)arg;
                }
                break;
            }
            case 'o': {
                zval **zp = va_arg(ap, zval **);
                if (Z_TYPE_P(arg) != IS_OBJECT) {
                    if (!silent) zend_wrong_parameter_error(ZPP_ERROR_EXPECTED_OBJECT, (int)arg_num, zend_zval_type_name(arg));
                    va_end(ap);
                    return FAILURE;
                }
                if (zp) *zp = arg;
                break;
            }
            case 'O': {
                zval **zp = va_arg(ap, zval **);
                {
                    zend_class_entry *ce = va_arg(ap, zend_class_entry *);
                    (void)ce;
                }
                if (Z_TYPE_P(arg) != IS_OBJECT) {
                    if (!silent) zend_wrong_parameter_error(ZPP_ERROR_EXPECTED_OBJECT, (int)arg_num, zend_zval_type_name(arg));
                    va_end(ap);
                    return FAILURE;
                }
                if (zp) *zp = arg;
                break;
            }
            case 'r': {
                zval **zp = va_arg(ap, zval **);
                if (Z_TYPE_P(arg) != IS_RESOURCE) {
                    if (!silent) zend_wrong_parameter_error(ZPP_ERROR_WRONG_ARG, (int)arg_num, "resource", zend_zval_type_name(arg));
                    va_end(ap);
                    return FAILURE;
                }
                if (zp) *zp = arg;
                break;
            }
            case 'C': {
                zend_class_entry **cep = va_arg(ap, zend_class_entry **);
                if (cep) *cep = NULL;
                break;
            }
            case 'f': {
                void *fi = va_arg(ap, void *);
                void *fic = va_arg(ap, void *);
                (void)fi; (void)fic;
                break;
            }
            default:
                /* unknown spec char: php would call this a bug */
                jhp_zext_log("Warning", "unsupported parse_parameters spec '%c'", c);
                break;
            }
            allow_null = 0;
            silent = 0;
            arg_num++;
            spec++;
        }
    }
    va_end(ap);
    return SUCCESS;
}

JHP_API int ZHP_FASTCALL zend_parse_parameters_none(void)
{
    zend_execute_data *call = zh_current_call;
    if (call && ZEND_CALL_NUM_ARGS(call) != 0) {
        zend_wrong_parameters_none_error();
        return FAILURE;
    }
    return SUCCESS;
}

JHP_API int ZHP_FASTCALL zend_parse_parameters_none_throw(void)
{
    return zend_parse_parameters_none();
}

/* fast paths php exports as functions (the macros in zend_API.h call these
   only on the slow/error path) */
JHP_API int ZHP_FASTCALL zend_parse_arg_long_slow(zval *arg, zend_long *dest, uint32_t arg_num, bool allow_null)
{
    if (!arg || Z_TYPE_P(arg) == IS_UNDEF) {
        if (allow_null) { *dest = 0; return 1; }
        zend_wrong_parameters_count_error((int)arg_num, 0);
        return 0;
    }
    if (allow_null && Z_TYPE_P(arg) == IS_NULL) { *dest = 0; return 1; }
    if (!zval_try_get_long(arg, dest)) {
        zend_wrong_parameter_error(ZPP_ERROR_WRONG_ARG, (int)arg_num, "int", zend_zval_type_name(arg));
        return 0;
    }
    return 1;
}

JHP_API int ZHP_FASTCALL zend_parse_arg_bool_slow(zval *arg, bool *dest, uint32_t arg_num, bool allow_null)
{
    (void)arg_num;
    if (!arg || Z_TYPE_P(arg) == IS_UNDEF || (allow_null && Z_TYPE_P(arg) == IS_NULL)) {
        if (allow_null || !arg) { *dest = 0; return 1; }
    }
    *dest = zend_is_true(arg) != 0;
    return 1;
}

JHP_API int ZHP_FASTCALL zend_parse_arg_str_slow(zval *arg, zend_string **dest, uint32_t arg_num, bool allow_null)
{
    if (!arg || Z_TYPE_P(arg) == IS_UNDEF) {
        if (allow_null) { *dest = NULL; return 1; }
        zend_wrong_parameters_count_error((int)arg_num, 0);
        return 0;
    }
    if (Z_TYPE_P(arg) == IS_NULL && allow_null) { *dest = NULL; return 1; }
    if (Z_TYPE_P(arg) != IS_STRING) {
        if (Z_TYPE_P(arg) == IS_TRUE || Z_TYPE_P(arg) == IS_FALSE ||
            Z_TYPE_P(arg) == IS_LONG || Z_TYPE_P(arg) == IS_DOUBLE) {
            _convert_to_string(arg);
        } else {
            zend_wrong_parameter_error(ZPP_ERROR_WRONG_ARG, (int)arg_num, "string", zend_zval_type_name(arg));
            return 0;
        }
    }
    *dest = Z_STR_P(arg);
    return 1;
}

JHP_API int ZHP_FASTCALL zend_parse_arg_str_or_long_slow(zval *arg, zend_string **dest_str,
                                                         zend_long *dest_long, uint32_t arg_num)
{
    if (Z_TYPE_P(arg) == IS_LONG) { *dest_long = Z_LVAL_P(arg); *dest_str = NULL; return 1; }
    return zend_parse_arg_str_slow(arg, dest_str, arg_num, 0);
}

/* ------------------------------------------------------------------ */
/* module registry                                                    */
/* ------------------------------------------------------------------ */

JHP_API zend_result ZHP_FASTCALL zend_register_module_ex(zend_module_entry *module, int module_type)
{
    zval z;
    if (!module) return FAILURE;
    ZVAL_PTR(&z, module);
    zend_hash_str_update(&module_registry, module->name, strlen(module->name), &z);
    module->type = (unsigned char)module_type;
    module->module_number = ++module_number;
    return SUCCESS;
}

JHP_API zend_result ZHP_FASTCALL zend_register_internal_module(zend_module_entry *module)
{
    return zend_register_module_ex(module, MODULE_TEMPORARY);
}

JHP_API zend_module_entry *ZHP_FASTCALL zend_hash_str_find_ptr_module(const char *name, size_t len)
{
    zval *v = zend_hash_str_find(&module_registry, name, len);
    return v ? (zend_module_entry *)Z_PTR_P(v) : NULL;
}

JHP_API void ZHP_FASTCALL zend_unregister_module(zend_module_entry *module)
{
    if (!module) return;
    if (module_registry_ready)
        zend_hash_str_del(&module_registry, module->name, strlen(module->name));
}

/* ------------------------------------------------------------------ */
/* calling back into PHP (not implemented: there is no PHP VM here)   */
/* ------------------------------------------------------------------ */

JHP_API zend_result ZHP_FASTCALL zend_call_function(void *fci, void *fcc)
{
    (void)fci; (void)fcc;
    jhp_zext_log("Warning", "JHP cannot call back into PHP code (zend_call_function)");
    return FAILURE;
}

JHP_API zend_result ZHP_FASTCALL zend_call_known_function_ex(void *fn, void *obj, void *called_scope,
                                                             uint32_t param_count, zval *params,
                                                             zval *retval, void *cache_slot)
{
    (void)fn; (void)obj; (void)called_scope; (void)param_count; (void)params; (void)retval; (void)cache_slot;
    return FAILURE;
}

JHP_API zend_result ZHP_FASTCALL zend_is_callable_ex(zval *callable, void *object, uint32_t check_flags,
                                                     zend_string **callable_name, void *cache, char **error)
{
    (void)callable; (void)object; (void)check_flags; (void)cache;
    if (callable_name) *callable_name = NULL;
    if (error) *error = NULL;
    return 0;
}

JHP_API void ZHP_FASTCALL zend_release_fcall_info_cache(void *fcc) { (void)fcc; }
JHP_API void ZHP_FASTCALL zend_fcall_info_init_empty(void *fci) { (void)fci; }
