# Direct loading of binary PHP extensions

JHP can `dlopen`/`LoadLibrary` a **PHP extension binary** (`bz2.so`, `php_openssl.dll`,
...) and call its functions in-process.  PHP itself is not involved: the symbols the
binary imports from PHP are exported by JHP, so the binary binds to JHP's own Zend
compatibility layer.

```bash
jhp --php-ext-dir=/path/to/php/ext --php-ext-load=bz2 script.jhp
```

```ini
jhp.php_ext.dir = C:/php/ext
jhp.php_ext.ext = bz2, gettext
```

Extension functions become **plain globals**, so they read like JS builtins:

```js
var c = bzcompress('hello');      // Uint8Array (41 bytes, BZh...)
var d = bzdecompress(c);          // 'hello'
gettext('hello');                 // 'hello'
```

Byte handling: a PHP string that is not valid UTF-8 is handed to JS as a
`Uint8Array`, and a `Uint8Array`/`TypedArray`/`ArrayBuffer` argument is passed to PHP
as its raw bytes.  JS strings cannot hold arbitrary bytes (QuickJS would rewrite every
invalid sequence as U+FFFD), so this is what keeps compress/decompress round-trips
byte-exact.  Arrays map to arrays (list and map keys both preserved), `int`/`float`/
`bool`/`null` map naturally, resources come back as `{type:'resource', id}`.

Resource handles come back as `{type:'resource', id}` and can be passed back in; whether
that works depends on the extension: `bzopen()` opens its file through PHP's stream layer,
which JHP does not implement yet, so it returns `false` (the scalar functions
`bzcompress`/`bzdecompress` are unaffected).

By-ref parameters are not modelled: an argument is copied into the call frame, and any
replacement the extension makes is discarded (the return value is unaffected).

The envelope form is still available for byte-exact payloads:

```js
php_ext_info();                       // {mode:'direct', loaded:true, modules:[...]}
php_ext_call_bytes('bzcompress', 'x'); // base64 payload
php_ext_call('bzdecompress', {b64:c}); // 'x'
```

## How it binds

1. **Import names.** The official Windows binaries import plain C names, and x64
   `__vectorcall` (`ZEND_FASTCALL`) symbols arrive decorated as `name@@N`, where `N` is
   the total argument bytes (`zend_hash_find@@16`, `_efree@@8`, `compare_function@@24`).
   Declaring a function with `__vectorcall` and the same byte count makes MSVC emit the
   same decorated name, so no `.def` forwarding is needed per symbol.
2. **Which names JHP exports.** `tools/zend_abi_gen.py` emits `src/compat/jhp_zend_stubs.c`
   from the measured import union (`tools/php8_abi_imports.txt`, 938 names in PHP 8.6.1).
   Only PHP-owned symbols are exported; libc and third-party entry points that
   `php8ts.dll` re-exports (zlib `inflate`/`crc32`, libxml2 `html*`, `libiconv`,
   `gettimeofday`) are deliberately skipped — an inert stub named `gettimeofday` once
   made every clock read inside JHP return 1970.  An extension needing one of them fails
   to load with an explicit `undefined symbol` instead of getting a stub.
3. **Layout drift.** `zend_string`, `zval`, `Bucket`, `HashTable`, `zend_execute_data`
   and `zend_resource` are identical in 8.3 and 8.6.  `zend_function_entry` is not:
   5 fields up to 8.3, 7 from 8.4 (`uint64_t flags` + two new pointers).  The function
   table reader therefore picks a layout from `zend_api` (`>= 20240924` = 8.4+), which is
   what fixed a `strlen` crash on a garbage `fname`.
4. **Calls.** A frame of `sizeof(zend_execute_data) + n * sizeof(zval)` is built per call,
   arguments are `ZVAL_COPY_VALUE`d into `ZEND_CALL_ARG`, and results cross the boundary
   as a JSON envelope (`{t:'s'|'n'|'d'|'b'|'a'|'r', v}`) with strings base64-encoded, so
   binary payloads survive intact.

## Implementing Zend as a library

`include/jhp_zend_abi.h` holds the hand-written structure/typedef surface;
`src/compat/jhp_zend_core.c` (allocator with size headers, `zend_string`, zval
conversions, HashTable on linear probing, arrays, output capture via `spprintf`/
`php_printf`, TSRM shim) and `src/compat/jhp_zend_api.c` (exceptions, ini entries,
resources, the full `zend_parse_parameters` format language, module registration) provide
it.  Both are compiled into the same runtime module the extensions bind against, so the
ABI is real rather than shimmed.

## Status

| extension | type | state |
|---|---|---|
| bz2, gettext, and other plain-function extensions | functions only | loads, calls, results byte-identical to the PHP CLI (see `tools/phpext_smoke.py`) |
| openssl, mbstring | objects, streams, `zend_call_function` | `dlopen` fails cleanly on `executor_globals` / `php_stream_*` / `zend_known_strings`, which are not implemented yet |
| sqlite3, mysqli | classes/objects | functions load, but `new SQLite3(...)`/`new mysqli(...)` need the object model (below) |

## Classes are not wired yet

`new mysqli(...)` / `new SQLite3(...)` need a real object model, which JHP does not have:
`zend_class_entry` and `zend_object` layouts, `zend_object_handlers` (its `read_property`
/ `write_property` / `get_properties` slots are read at fixed offsets), `create_object`
dispatch, class registration from `zend_function_entry` tables, constants, inheritance,
and `zend_call_function` for the callbacks extensions make back into PHP code.  mysqli
additionally needs the `php_stream` socket layer (mysqlnd).  Returning a half-built
object would corrupt memory, so object results currently raise a clear error instead.
This is the next milestone; nothing in the ABI below needs to change for it.

Windows note: official binaries import from `php8ts.dll`, while JHP's runtime module is
`jhp8ts.dll`, so a `php8ts.dll` forwarder next to `jhp.exe` is required before the
official DLLs can bind (the loader says so explicitly when it is missing).

## Testing

```bash
python3 tools/phpext_smoke.py --jhp build/bin/jhp \
    --ext-dir /tmp/php-8.3.14/modules --ext bz2 --php /tmp/php-8.3.14/sapi/cli/php
```

The script loads the binary, checks the module shows up with its function count, verifies
the compressed stream is a real `BZh` bzip2 stream, round-trips it, and compares the
compressed bytes with the reference `php` CLI.  `ctest` also runs `tests/cases/phpext.jhp`,
which asserts a clean, explanatory failure when no extension is configured.
