/* jhp_zend_abi.h - the slice of the Zend ABI that PHP extension binaries need.
 *
 * JHP is not a PHP embedder: it *is* the host.  A php_*.dll coming from an
 * official PHP build was compiled against php-src headers and imports the Zend
 * API from php8ts.dll by name.  This header plus src/compat/jhp_zend_*.c
 * provide those symbols, so such binaries can be loaded straight into the JHP
 * process with LoadLibrary/dlopen, with no PHP runtime shipped alongside.
 *
 * Layouts below are transcribed from php-src 8.6 (Zend/zend_types.h,
 * zend_compile.h, zend_API.h, zend_modules.h, zend_ini.h) and are checked
 * field by field by tools/zend_abi_check.py, which compiles the same offsets
 * against a real php-src tree.  8.3 and 8.6 agree on everything we use.
 */
#ifndef JHP_ZEND_ABI_H
#define JHP_ZEND_ABI_H

#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>

#include "jhp_export.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- base types ---------------------------------------------------- */

typedef int64_t       zend_long;
typedef uint64_t      zend_ulong;
typedef unsigned char zend_uchar;
typedef int           zend_bool;
typedef size_t        zend_size_t;
typedef enum { SUCCESS = 0, FAILURE = -1 } zend_result;

/* PHP marks hot functions ZEND_FASTCALL, which is __vectorcall on MSVC x64.
 * That is where the zend_hash_find@@16 style import names come from.  If our
 * implementations use the same convention the linker decorates them the same
 * way, so an import by decorated name resolves without any .def trickery. */
#if defined(_WIN32) && defined(_M_X64)
#  define ZHP_FASTCALL __vectorcall
#else
#  define ZHP_FASTCALL
#endif

/* ---- refcounted / strings ------------------------------------------ */

typedef struct _zend_refcounted_h {
    uint32_t refcount;
    union {
        struct {
            zend_uchar type;
            zend_uchar flags;
            uint16_t   gc_info;
        } v;
        uint32_t type_info;
    } u;
} zend_refcounted_h;

typedef struct _zend_refcounted {
    zend_refcounted_h gc;
} zend_refcounted;

typedef struct _zend_string {
    zend_refcounted_h gc;
    zend_ulong        h;
    size_t            len;
    char              val[1];
} zend_string;

typedef struct _zval_struct zval;
typedef struct _zend_array   zend_array;
typedef struct _zend_array   HashTable;
typedef struct _zend_object  zend_object;
typedef struct _zend_resource zend_resource;
typedef struct _zend_reference zend_reference;
typedef struct _zend_class_entry zend_class_entry;
typedef union  _zend_function zend_function;
typedef struct _zend_execute_data zend_execute_data;
typedef struct _zend_op zend_op;
typedef struct _zend_module_entry zend_module_entry;
typedef struct _zend_ini_entry zend_ini_entry;
typedef struct _zend_ini_entry_def zend_ini_entry_def;

typedef union _zend_value {
    zend_long         lval;
    double            dval;
    zend_refcounted  *counted;
    zend_string      *str;
    zend_array       *arr;
    zend_object      *obj;
    zend_resource    *res;
    zend_reference   *ref;
    void             *ast;
    zval             *zv;
    void             *ptr;
    zend_class_entry *ce;
    zend_function    *func;
    struct { uint32_t w1, w2; } ww;
} zend_value;

typedef struct _zval_struct {
    zend_value value;
    union {
        uint32_t type_info;
        struct {
            zend_uchar type;
            zend_uchar type_flags;
            union { uint16_t extra; } u;
        } v;
    } u1;
    union {
        uint32_t next;
        uint32_t cache_slot;
        uint32_t opline_num;
        uint32_t lineno;
        uint32_t num_args;
        uint32_t fe_pos;
        uint32_t fe_iter_idx;
        uint32_t guard;
        uint32_t constant_flags;
        uint32_t extra;
    } u2;
} zval;

/* ---- zval types ----------------------------------------------------- */

#define IS_UNDEF                     0
#define IS_NULL                      1
#define IS_FALSE                     2
#define IS_TRUE                      3
#define IS_LONG                      4
#define IS_DOUBLE                    5
#define IS_STRING                    6
#define IS_ARRAY                     7
#define IS_OBJECT                    8
#define IS_RESOURCE                  9
#define IS_REFERENCE                10
#define IS_CONSTANT_AST             11
#define IS_CALLABLE                 12
#define IS_ITERABLE                 13
#define IS_VOID                     14

/* type_info flags */
#define Z_TYPE_FLAGS_SHIFT           8
#define Z_TYPE_FLAGS(zv)             ((zv).u1.v.type_flags)
#define Z_TYPE_FLAGS_P(zv)           Z_TYPE_FLAGS(*(zv))
#define ZSTR_IS_INTERNED(s)          ((s)->gc.u.v.flags & (1u << 4))
/* the GC_* macros accept zend_refcounted*; its first member is the header */
#define GC_TYPE_INFO(g)              (((zend_refcounted_h *)(g))->u.type_info)
#define GC_TYPE(g)                   (((zend_refcounted_h *)(g))->u.v.type)
#define GC_FLAGS(g)                  (((zend_refcounted_h *)(g))->u.v.flags)
#define GC_REFCOUNT(g)               (((zend_refcounted_h *)(g))->refcount)
#define GC_IS_INTERNED(g)            (((zend_refcounted_h *)(g))->u.v.flags & (1u << 4))

/* ---- hash table ----------------------------------------------------- */

typedef struct _Bucket {
    zval            val;
    zend_ulong      h;
    zend_string    *key;
} Bucket;

typedef void (*dtor_func_t)(zval *);

struct _zend_array {
    zend_refcounted_h gc;
    union {
        struct {
            zend_uchar flags;
            zend_uchar _unused;
            zend_uchar nIteratorsCount;
            zend_uchar _unused2;
        } v;
        uint32_t flags;
    } u;
    uint32_t          nTableMask;
    Bucket           *arData;
    uint32_t          nNumUsed;
    uint32_t          nNumOfElements;
    uint32_t          nTableSize;
    uint32_t          nInternalPointer;
    zend_long         nNextFreeElement;
    dtor_func_t       pDestructor;
};

#define HT_MIN_SIZE            8
#define HT_INVALID_IDX         ((uint32_t)-1)
#define HASH_KEY_IS_STRING     1
#define HASH_KEY_IS_LONG       2
#define HASH_KEY_NON_EXISTENT  3
#define HT_IS_INITIALIZED(ht)  ((ht)->nTableMask != 0)
#define HASH_FLAG_PACKED       (1u << 2)
#define HT_IS_PACKED(ht)       (((ht)->u.flags & HASH_FLAG_PACKED) != 0)

/* ---- functions ------------------------------------------------------ */

typedef void (*zif_handler)(zend_execute_data *execute_data, zval *return_value);

typedef struct _zend_internal_arg_info {
    const char *name;
    uint32_t    type_info;   /* zend_type: opaque for us */
    uint8_t     pass_by_reference;
    uint8_t     is_variadic;
} zend_internal_arg_info;

typedef struct _zend_arg_info {
    zend_string *name;
    uint32_t     type_info;
    uint8_t      pass_by_reference;
    uint8_t      is_variadic;
} zend_arg_info;

typedef struct _zend_function_entry {
    const char                    *fname;
    zif_handler                    handler;
    const zend_internal_arg_info  *arg_info;
    uint32_t                       num_args;
    uint64_t                       flags;
    const void                    *frameless_function_infos;
    const char                    *doc_comment;
} zend_function_entry;

/* the "common" head every zend_function variant shares (php-src 8.6) */
#define ZH_FUNCTION_COMMON_HEAD \
    zend_uchar        type; \
    zend_uchar        arg_flags[3]; \
    uint32_t          fn_flags; \
    zend_string      *function_name; \
    zend_class_entry *scope; \
    zend_function    *prototype; \
    uint32_t          num_args; \
    uint32_t          required_num_args; \
    zend_arg_info    *arg_info; \
    void             *attributes; \
    void            **run_time_cache; \
    zend_string      *doc_comment; \
    uint32_t          T; \
    uint32_t          fn_flags2; \
    const void       *prop_info

typedef struct _zend_function_common {
    ZH_FUNCTION_COMMON_HEAD;
} zend_function_common;

typedef struct _zend_internal_function {
    ZH_FUNCTION_COMMON_HEAD;
    zif_handler        handler;
    zend_module_entry *module;
    const void        *frameless_function_infos;
    void              *reserved[4];
} zend_internal_function;

union _zend_function {
    zend_uchar              type;
    zend_function_common    common;
    zend_internal_function  internal_function;
};

#define ZEND_INTERNAL_FUNCTION 1
#define ZEND_USER_FUNCTION     2
#define ZEND_OVERLOADED_FUNCTION 5

/* fn_flags bits we look at */
#define ZEND_ACC_VARIADIC          0x01000000u
#define ZEND_ACC_STATIC            0x00000010u
#define ZEND_ACC_DEPRECATED        0x00200000u

/* call frame: user handlers read arguments as zvals laid out right after the
 * execute data, exactly like the engine's call frame. */
struct _zend_execute_data {
    const zend_op     *opline;
    zend_execute_data *call;
    zval              *return_value;
    zend_function     *func;
    zval               This;              /* this + call_info + num_args */
    zend_execute_data *prev_execute_data;
    zend_array        *symbol_table;
    void             **run_time_cache;
    zend_array        *extra_named_params;
};

#define ZEND_CALL_ARG(call, n) \
    (((zval *)(((char *)(call)) + sizeof(zend_execute_data))) + ((n) - 1))
#define ZEND_CALL_NUM_ARGS(call) ((call)->This.u2.num_args)

/* ---- modules --------------------------------------------------------- */

typedef struct _zend_module_dep {
    const char *name;
    const char *rel;
    const char *version;
} zend_module_dep;

typedef struct _zend_ini_entry_def {
    const char *name;
    void       *on_modify;      /* ZEND_INI_MH */
    void       *mh_arg1;
    void       *mh_arg2;
    void       *mh_arg3;
    const char *value;
    void       *displayer;
    uint32_t    value_length;
    uint16_t    name_length;
    uint8_t     modifiable;
} zend_ini_entry_def;

struct _zend_module_entry {
    unsigned short   size;
    unsigned int     zend_api;
    unsigned char    zend_debug;
    unsigned char    zts;
    const zend_ini_entry_def *ini_entry;
    const zend_module_dep   *deps;
    const char              *name;
    const zend_function_entry *functions;
    zend_result    (*module_startup_func)(int type, int module_number);
    zend_result    (*module_shutdown_func)(int type, int module_number);
    zend_result    (*request_startup_func)(int type, int module_number);
    zend_result    (*request_shutdown_func)(int type, int module_number);
    void           (*info_func)(zend_module_entry *zend_module);
    const char      *version;
    size_t           globals_size;
#ifdef ZTS
    void           **globals_id_ptr;
#else
    void            *globals_ptr;
#endif
    void           (*globals_ctor)(void *global);
    void           (*globals_dtor)(void *global);
    zend_result    (*post_deactivate_func)(void);
    int              module_started;
    unsigned char    type;
    void            *handle;
    int              module_number;
    const char      *build_id;
};

#define MODULE_PERSISTENT 1
#define MODULE_TEMPORARY  2
#define MODULE_PERSISTENT_TEMPORARY (MODULE_PERSISTENT|MODULE_TEMPORARY)

/* ---- ini -------------------------------------------------------------- */

struct _zend_ini_entry {
    zend_string *name;
    void        *on_modify;
    void        *mh_arg1;
    void        *mh_arg2;
    void        *mh_arg3;
    zend_string *value;
    zend_string *orig_value;
    void       (*displayer)(zend_ini_entry *ini_entry, int type);
    int          module_number;
    uint8_t      modifiable;
    uint8_t      orig_modifiable;
    uint8_t      modified;
    const zend_ini_entry_def *def;
};

#define ZEND_INI_USER    1
#define ZEND_INI_PERDIR  2
#define ZEND_INI_SYSTEM  4
#define ZEND_INI_ALL     (ZEND_INI_USER|ZEND_INI_PERDIR|ZEND_INI_SYSTEM)

/* ---- resources --------------------------------------------------------- */

struct _zend_resource {
    zend_refcounted_h gc;
    zend_long         handle;
    int               type;
    void             *ptr;
};

struct _zend_reference {
    zend_refcounted_h gc;
    zval              val;
};

/* ---- misc --------------------------------------------------------------- */

#define IS_STR_PERSISTENT (1u << 4)
#define IS_STR_INTERNED   (1u << 4)
#define IS_STR_PERMANENT  (1u << 7)
#define IS_ARRAY_IMMUTABLE (1u << 6)
#define GC_IMMUTABLE       (1u << 6)
#define GC_PERSISTENT      (1u << 4)
#define GC_NOT_COLLECTABLE (1u << 7)

#ifdef __cplusplus
}
#endif

#endif /* JHP_ZEND_ABI_H */
