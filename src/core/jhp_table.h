/* jhp_table.h - insertion ordered string map (environment, ini, headers) */
#ifndef JHP_TABLE_H
#define JHP_TABLE_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    char    *key;
    char    *value;
    uint32_t hash;
} jhp_kv;

typedef struct {
    jhp_kv  *items;
    size_t   count;
    size_t   cap;
    int32_t *index;      /* open addressing, -1 = empty */
    size_t   index_cap;
} jhp_table;

void        jhp_table_init(jhp_table *t);
void        jhp_table_free(jhp_table *t);
/* copies key and value */
int         jhp_table_set(jhp_table *t, const char *key, const char *value);
int         jhp_table_set_len(jhp_table *t, const char *key, const char *value, size_t vlen);
const char *jhp_table_get(const jhp_table *t, const char *key);
size_t      jhp_table_count(const jhp_table *t);
const char *jhp_table_key_at(const jhp_table *t, size_t i);
const char *jhp_table_value_at(const jhp_table *t, size_t i);

#endif
