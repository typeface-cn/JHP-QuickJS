/*
 * jhp_prelude.js - the "PHP standard library" of JHP, written in JavaScript
 * on top of the small C primitive set exposed as globalThis.__jhp.
 *
 * It is evaluated once per request, before the template.  Everything defined
 * here becomes a real global, so templates can call echo(), strlen(), $_GET
 * and friends just like in PHP.
 */
(function () {
    'use strict';

    var J = globalThis.__jhp;
    var G = globalThis;

    /* ------------------------------------------------------------------ */
    /* output buffering                                                   */
    /* ------------------------------------------------------------------ */
    var bufStack = [];   /* {data, callback} */

    function out(s) {
        if (bufStack.length)
            bufStack[bufStack.length - 1].data += s;
        else
            J.write(s);
    }
    G.__jhp_out = out;

    function echo() {
        var s = '';
        for (var i = 0; i < arguments.length; i++) {
            var v = arguments[i];
            s += (v === null || v === undefined) ? ''
               : (typeof v === 'object' ? 'Array' : String(v));
        }
        out(s);
    }

    function print(s) {
        out(s === null || s === undefined ? '' : String(s));
        return 1;
    }

    function ob_start(cb) {
        bufStack.push({ data: '', callback: typeof cb === 'function' ? cb : null });
        return true;
    }
    function ob_get_contents() {
        return bufStack.length ? bufStack[bufStack.length - 1].data : '';
    }
    function ob_get_level() { return bufStack.length; }
    function ob_get_clean() {
        if (!bufStack.length) return false;
        var top = bufStack.pop();
        return top.data;
    }
    function ob_end_clean() {
        if (!bufStack.length) return false;
        bufStack.pop();
        return true;
    }
    function ob_end_flush() {
        if (!bufStack.length) return false;
        var top = bufStack.pop();
        if (top.callback) out(String(top.callback(top.data, 2) || ''));
        else out(top.data);
        return true;
    }
    function ob_flush() {
        if (!bufStack.length) return false;
        var top = bufStack[bufStack.length - 1];
        if (top.callback) out(String(top.callback(top.data, 1) || ''));
        else out(top.data);
        top.data = '';
        return true;
    }
    function flush() { J.flush(); }

    /* ------------------------------------------------------------------ */
    /* types                                                              */
    /* ------------------------------------------------------------------ */
    function is_object(v) { return v !== null && typeof v === 'object' && !Array.isArray(v); }
    function is_function(v) { return typeof v === 'function'; }
    function is_callable(v) {
        if (typeof v === 'function') return true;
        if (typeof v === 'string') {
            var s = String(v), at = s.indexOf('::');
            if (at >= 0) {
                var holder = G[s.substring(0, at)] || userFuncs[s.substring(0, at)];
                return !!holder && typeof holder[s.substring(at + 2)] === 'function';
            }
            return typeof userFuncs[s] === 'function' || typeof G[s] === 'function';
        }
        if (Array.isArray(v) && v.length === 2) {
            var h = typeof v[0] === 'string' ? G[v[0]] : v[0];
            return !!h && typeof h[v[1]] === 'function';
        }
        return false;
    }
    function is_numeric(v) {
        if (typeof v === 'number') return isFinite(v);
        if (typeof v !== 'string') return false;
        return v.trim() !== '' && !isNaN(Number(v));
    }
    function is_scalar(v) {
        return typeof v === 'string' || typeof v === 'number' || typeof v === 'boolean';
    }
    function gettype(v) {
        if (v === null || v === undefined) return 'NULL';
        if (Array.isArray(v)) return 'array';
        if (typeof v === 'number') return Number.isInteger(v) ? 'integer' : 'double';
        if (typeof v === 'boolean') return 'boolean';
        if (typeof v === 'string') return 'string';
        return 'object';
    }
    function intval(v, base) {
        if (typeof v === 'number') return v < 0 ? Math.ceil(v) : Math.floor(v);
        if (typeof v === 'boolean') return v ? 1 : 0;
        if (v === null || v === undefined) return 0;
        var s = String(v).replace(/^\s+/, '');
        if (!base) {
            var m = s.match(/^([+-]?)(0[xX][0-9a-fA-F]+|0[bB][01]+)/);
            if (m) {
                var sign = m[1] === '-' ? -1 : 1;
                var n0 = /^0[xX]/.test(m[2]) ? parseInt(m[2].substr(2), 16)
                                             : parseInt(m[2].substr(2), 2);
                return sign * n0;
            }
            base = 10;                     /* "012" is 12 since PHP 7 */
        }
        if (base === 16) s = s.replace(/^([+-]?)0[xX]/, '$1');
        var n = parseInt(s, base);
        return isNaN(n) ? 0 : n;
    }
    function floatval(v) {
        if (typeof v === 'number') return v;
        var n = parseFloat(String(v));
        return isNaN(n) ? 0 : n;
    }
    function strval(v) { return v === null || v === undefined ? '' : String(v); }
    function boolval(v) {
        if (v === null || v === undefined || v === false) return false;
        if (typeof v === 'number') return v !== 0;
        if (typeof v === 'string') return v !== '' && v !== '0';
        if (typeof v === 'object') return Object.keys(v).length > 0;
        return true;
    }
    function settype(obj, key, type) {
        obj[key] = type === 'integer' ? intval(obj[key]) : type === 'float' ? floatval(obj[key])
            : type === 'string' ? strval(obj[key]) : type === 'boolean' ? !!obj[key] : obj[key];
        return true;
    }

    function isset() {
        for (var i = 0; i < arguments.length; i++) {
            if (arguments[i] === null || arguments[i] === undefined) return false;
        }
        return true;
    }
    function empty_(v) {
        if (v === null || v === undefined || v === false) return true;
        if (typeof v === 'number') return v === 0;
        if (typeof v === 'string') return v === '' || v === '0';
        if (Array.isArray(v)) return v.length === 0;
        if (typeof v === 'object') return Object.keys(v).length === 0;
        return false;
    }

    /* ------------------------------------------------------------------ */
    /* strings                                                            */
    /* ------------------------------------------------------------------ */
    function strlen(s) {
        if (s === null || s === undefined) return 0;
        return J.byteLength ? J.byteLength(String(s)) : String(s).length;
    }
    function substr(s, start, len) {
        s = String(s === null || s === undefined ? '' : s);
        if (start < 0) start = Math.max(0, s.length + start);
        if (len === undefined || len === null) return s.substring(start);
        if (len < 0) return s.substring(start, Math.max(start, s.length + len));
        return s.substr(start, len);
    }
    function strpos(hay, needle, offset) {
        var i = String(hay).indexOf(String(needle), offset || 0);
        return i < 0 ? false : i;
    }
    function stripos(hay, needle, offset) {
        var i = String(hay).toLowerCase().indexOf(String(needle).toLowerCase(), offset || 0);
        return i < 0 ? false : i;
    }
    function strrpos(hay, needle) {
        var i = String(hay).lastIndexOf(String(needle));
        return i < 0 ? false : i;
    }
    function strstr(hay, needle, before) {
        var s = String(hay), n = String(needle);
        var i = s.indexOf(n);
        if (i < 0) return false;
        return before ? s.substring(0, i) : s.substring(i);
    }
    function str_ireplace(search, replace, subject) {
        var s = String(subject);
        var re = new RegExp(String(search).replace(/[.*+?^${}()|[\]\\]/g, '\\$&'), 'gi');
        return s.replace(re, String(replace));
    }
    function str_pad(s, len, pad, type) {
        s = String(s); pad = pad === undefined ? ' ' : String(pad);
        if (s.length >= len) return s;
        var need = len - s.length, fill = '';
        while (fill.length < need) fill += pad;
        fill = fill.substr(0, need);
        if (type === 'STR_PAD_LEFT' || type === 0) return fill + s;
        if (type === 'STR_PAD_BOTH' || type === 2) {
            var l = Math.floor(need / 2);
            return fill.substr(0, l) + s + fill.substr(0, need - l);
        }
        return s + fill;
    }
    function strtolower(s) { return String(s).toLowerCase(); }
    function strtoupper(s) { return String(s).toUpperCase(); }
    /* PHP folds the first *byte*, so a multi-byte lead is left alone */
    function ucfirst(s) {
        s = String(s);
        var c = s.charAt(0);
        return (/^[a-z]$/.test(c) ? c.toUpperCase() : c) + s.slice(1);
    }
    function lcfirst(s) {
        s = String(s);
        var c = s.charAt(0);
        return (/^[A-Z]$/.test(c) ? c.toLowerCase() : c) + s.slice(1);
    }
    function ucwords(s) {
        return String(s).replace(/\b[a-z]/g, function (c) { return c.toUpperCase(); });
    }
    function trim(s, chars) {
        if (chars === undefined) return String(s).trim();
        var set = String(chars).split('');
        var r = String(s), i = 0, j = r.length;
        while (i < j && set.indexOf(r[i]) >= 0) i++;
        while (j > i && set.indexOf(r[j - 1]) >= 0) j--;
        return r.substring(i, j);
    }
    function ltrim(s, chars) {
        if (chars === undefined) return String(s).replace(/^\s+/, '');
        var set = String(chars).split(''), r = String(s), i = 0;
        while (i < r.length && set.indexOf(r[i]) >= 0) i++;
        return r.substring(i);
    }
    function rtrim(s, chars) {
        if (chars === undefined) return String(s).replace(/\s+$/, '');
        var set = String(chars).split(''), r = String(s), j = r.length;
        while (j > 0 && set.indexOf(r[j - 1]) >= 0) j--;
        return r.substring(0, j);
    }
    function explode(delim, s, limit) {
        var str = String(s), d = String(delim);
        if (d === '') return [str];
        var parts = str.split(d);
        if (limit === undefined || limit === null || limit === 0) return parts;
        if (limit > 0) {
            if (parts.length <= limit) return parts;
            var head = parts.slice(0, limit - 1);
            head.push(parts.slice(limit - 1).join(d));   /* PHP keeps the tail whole */
            return head;
        }
        var n = parts.length + limit;
        return n <= 0 ? [] : parts.slice(0, n);
    }
    function implode(glue, arr) {
        if (arr === undefined) { arr = glue; glue = ''; }
        if (!Array.isArray(arr)) arr = Object.keys(arr || {}).map(function (k) { return arr[k]; });
        return arr.join(String(glue));
    }
    function strrev(s) { return String(s).split('').reverse().join(''); }
    function str_split(s, n) {
        s = String(s); n = n || 1;
        var r = [];
        for (var i = 0; i < s.length; i += n) r.push(s.substr(i, n));
        return r;
    }
    function substr_count(hay, needle) {
        if (!needle) return 0;
        return String(hay).split(String(needle)).length - 1;
    }
    function nl2br(s) { return String(s).replace(/\r\n|\r|\n/g, '<br />\n'); }
    function htmlspecialchars(s, flags, enc, doubleEncode) {
        s = String(s === null || s === undefined ? '' : s);
        s = s.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;')
             .replace(/"/g, '&quot;').replace(/'/g, '&#039;');
        return s;
    }
    function htmlentities(s) { return htmlspecialchars(s); }
    var _ENTITIES = {
        amp: '&', lt: '<', gt: '>', quot: '"', apos: "'", nbsp: '\u00a0',
        copy: '\u00a9', reg: '\u00ae', trade: '\u2122', hellip: '\u2026',
        mdash: '\u2014', ndash: '\u2013', laquo: '\u00ab', raquo: '\u00bb',
        lsquo: '\u2018', rsquo: '\u2019', ldquo: '\u201c', rdquo: '\u201d',
        bull: '\u2022', middot: '\u00b7', deg: '\u00b0', plusmn: '\u00b1',
        frac12: '\u00bd', frac14: '\u00bc', frac34: '\u00be',
        times: '\u00d7', divide: '\u00f7', euro: '\u20ac', pound: '\u00a3',
        yen: '\u00a5', cent: '\u00a2', sect: '\u00a7', para: '\u00b6',
        sup2: '\u00b2', sup3: '\u00b3', szlig: '\u00df', eacute: '\u00e9'
    };
    /* one pass, no re-decoding: "&amp;quot;" stays "&quot;" like PHP */
    function html_entity_decode(s, flags) {
        return String(s === null || s === undefined ? '' : s).replace(
            /&(?:#([0-9]+)|#[xX]([0-9a-fA-F]+)|([a-zA-Z][a-zA-Z0-9]*));/g,
            function (all, dec, hex, name) {
                if (dec) return String.fromCodePoint(parseInt(dec, 10));
                if (hex) return String.fromCodePoint(parseInt(hex, 16));
                var v = _ENTITIES[name];
                return v === undefined ? all : v;
            });
    }
    function strip_tags(s) { return String(s).replace(/<[^>]*>/g, ''); }
    function nl2br_ok() { return true; }
    /* UTF-8 byte view of a string: PHP's byte-oriented helpers need it. */
    function _u8bytes(s) {
        var out = [], str = String(s), i = 0;
        while (i < str.length) {
            var c = str.charCodeAt(i++);
            if (c >= 0xD800 && c <= 0xDBFF && i < str.length) {
                var lo = str.charCodeAt(i);
                if (lo >= 0xDC00 && lo <= 0xDFFF) {
                    i++;
                    c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
                }
            }
            if (c < 0x80) out.push(c);
            else if (c < 0x800) out.push(0xC0 | (c >> 6), 0x80 | (c & 0x3F));
            else if (c < 0x10000) out.push(0xE0 | (c >> 12), 0x80 | ((c >> 6) & 0x3F), 0x80 | (c & 0x3F));
            else out.push(0xF0 | (c >> 18), 0x80 | ((c >> 12) & 0x3F),
                          0x80 | ((c >> 6) & 0x3F), 0x80 | (c & 0x3F));
        }
        return out;
    }
    function bin2hex(s) {
        var b = _u8bytes(s), r = '';
        for (var i = 0; i < b.length; i++) r += (b[i] < 16 ? '0' : '') + b[i].toString(16);
        return r;
    }
    /* decode a UTF-8 byte array back into a string (invalid bytes -> U+FFFD) */
    function _u8str(bytes) {
        var r = '', i = 0, n = bytes.length;
        while (i < n) {
            var b0 = bytes[i], cp = 0xFFFD, k = 1;
            if (b0 < 0x80) { cp = b0; }
            else if ((b0 & 0xE0) === 0xC0 && i + 1 < n && (bytes[i + 1] & 0xC0) === 0x80) {
                cp = ((b0 & 0x1F) << 6) | (bytes[i + 1] & 0x3F); k = 2;
            } else if ((b0 & 0xF0) === 0xE0 && i + 2 < n &&
                       (bytes[i + 1] & 0xC0) === 0x80 && (bytes[i + 2] & 0xC0) === 0x80) {
                cp = ((b0 & 0x0F) << 12) | ((bytes[i + 1] & 0x3F) << 6) | (bytes[i + 2] & 0x3F); k = 3;
            } else if ((b0 & 0xF8) === 0xF0 && i + 3 < n &&
                       (bytes[i + 1] & 0xC0) === 0x80 && (bytes[i + 2] & 0xC0) === 0x80 &&
                       (bytes[i + 3] & 0xC0) === 0x80) {
                cp = ((b0 & 0x07) << 18) | ((bytes[i + 1] & 0x3F) << 12) |
                     ((bytes[i + 2] & 0x3F) << 6) | (bytes[i + 3] & 0x3F); k = 4;
            }
            r += String.fromCodePoint(cp);
            i += k;
        }
        return r;
    }
    function hex2bin(s) {
        s = String(s);
        if (s.length % 2 !== 0 || /[^0-9a-fA-F]/.test(s)) return false;
        var bytes = [];
        for (var i = 0; i < s.length; i += 2) bytes.push(parseInt(s.substr(i, 2), 16));
        return _u8str(bytes);
    }
    function sprintf(fmt) {
        var args = Array.prototype.slice.call(arguments, 1);
        var ai = 0;
        return String(fmt).replace(/%(\d+\$)?([-+ 0]*)(\d+)?(?:\.(\d+))?([bcdeEfFgGosuxX%])/g,
            function (m, pos, flags, width, prec, spec) {
                if (spec === '%') return '%';
                var v;
                if (pos) v = args[parseInt(pos, 10) - 1];
                else v = args[ai++];
                var out;
                switch (spec) {
                case 's': out = String(v === null || v === undefined ? '' : v); break;
                case 'd': case 'i': out = String(Math.trunc(Number(v) || 0)); break;
                case 'u': out = String(Math.trunc(Number(v) || 0) >>> 0); break;
                case 'f': case 'F': out = Number(v || 0).toFixed(prec === undefined ? 6 : Number(prec)); break;
                case 'e': case 'E':
                    out = Number(v || 0).toExponential(prec === undefined ? 6 : Number(prec));
                    if (spec === 'E') out = out.toUpperCase();
                    break;
                case 'g': case 'G':
                    out = String(Number(v || 0));
                    if (spec === 'G') out = out.toUpperCase();
                    break;
                case 'x': out = (Number(v) >>> 0).toString(16); break;
                case 'X': out = (Number(v) >>> 0).toString(16).toUpperCase(); break;
                case 'o': out = (Number(v) >>> 0).toString(8); break;
                case 'b': out = (Number(v) >>> 0).toString(2); break;
                case 'c': out = String.fromCharCode(Number(v) || 0); break;
                default: out = m;
                }
                if (prec !== undefined && (spec === 's')) out = out.substr(0, Number(prec));
                if (width) {
                    width = Number(width);
                    if (out.length < width) {
                        var padChar = flags.indexOf('0') >= 0 ? '0' : ' ';
                        var pad = String(padChar).repeat(width - out.length);
                        out = flags.indexOf('-') >= 0 ? out + pad : pad + out;
                    }
                }
                if (flags.indexOf('+') >= 0 && Number(v) > 0 && 'difF'.indexOf(spec) >= 0)
                    out = '+' + out;
                return out;
            });
    }
    function printf(fmt) {
        out(sprintf.apply(null, arguments));
        return arguments.length - 1;
    }
    function number_format(n, dec, decPoint, thousandsSep) {
        dec = dec === undefined ? 0 : dec;
        decPoint = decPoint === undefined ? '.' : decPoint;
        thousandsSep = thousandsSep === undefined ? ',' : thousandsSep;
        var s = Number(n).toFixed(dec);
        var parts = s.split('.');
        parts[0] = parts[0].replace(/\B(?=(\d{3})+(?!\d))/g, thousandsSep);
        return parts.join(decPoint);
    }
    function wordwrap(s, width, brk, cut) {
        width = width || 75; brk = brk || '\n';
        return String(s).split('\n').map(function (line) {
            var res = '', cur = '';
            line.split(' ').forEach(function (w) {
                if ((cur + ' ' + w).trim().length > width) { res += (res ? brk : '') + cur.trim(); cur = w; }
                else cur += ' ' + w;
            });
            return res + (res ? brk : '') + cur.trim();
        }).join('\n');
    }

    /* ------------------------------------------------------------------ */
    /* arrays                                                             */
    /* ------------------------------------------------------------------ */
    function count(v, mode) {
        if (v === null || v === undefined) return 0;
        if (typeof v !== 'object') return 1;
        var keys = Object.keys(v), n = keys.length;
        if (mode === 1) {              /* only nested arrays add to the total */
            for (var i = 0; i < keys.length; i++) {
                var item = v[keys[i]];
                if (item !== null && typeof item === 'object') n += count(item, 1);
            }
        }
        return n;
    }
    function array_keys(o) {
        if (Array.isArray(o)) return o.map(function (_, i) { return i; });
        return Object.keys(o || {});
    }
    function array_values(o) {
        if (Array.isArray(o)) return o.slice();
        return Object.keys(o || {}).map(function (k) { return o[k]; });
    }
    function array_merge() {
        var arrays = Array.prototype.slice.call(arguments);
        if (arrays.every(Array.isArray)) {
            var r = [];
            arrays.forEach(function (a) { r = r.concat(a); });
            return r;
        }
        var out = {};
        arrays.forEach(function (a) {
            Object.keys(a || {}).forEach(function (k) { out[k] = a[k]; });
        });
        return out;
    }
    /* PHP callables: a function, or a name ("strtoupper", "Cls::m") */
    function _resolveCallable(cb) {
        if (typeof cb === 'function') return cb;
        var name = String(cb);
        var at = name.indexOf('::');
        if (at >= 0) {
            var cls = String(cb).substring(0, at), meth = name.substring(at + 2);
            var holder = G[cls] || userFuncs[cls];
            var m = holder ? holder[meth] : undefined;
            if (typeof m === 'function') return function () { return m.apply(holder, arguments); };
        } else if (typeof userFuncs[name] === 'function') {
            return userFuncs[name];
        } else if (typeof G[name] === 'function') {
            return G[name];
        }
        return function () { return null; };
    }
    function _valueAt(a, i) {
        if (a === null || a === undefined) return undefined;
        return Array.isArray(a) ? a[i] : a[String(i)];
    }
    function array_map(cb, arr) {
        var fn = _resolveCallable(cb);
        var lists = Array.prototype.slice.call(arguments, 1);
        if (lists.length > 1) {
            var n = 0, out = [];
            lists.forEach(function (a) { n = Math.max(n, count(a)); });
            for (var i = 0; i < n; i++) {
                out.push(fn.apply(null, lists.map(function (a) { return _valueAt(a, i); })));
            }
            return out;
        }
        if (Array.isArray(arr)) return arr.map(function (v, i) { return fn(v, i); });
        var o = {};
        Object.keys(arr || {}).forEach(function (k) { o[k] = fn(arr[k], k); });
        return o;
    }
    function array_filter(arr, cb, mode) {
        var byKey = (mode & 2) === 2;
        if (Array.isArray(arr)) {
            return arr.filter(function (v, i) {
                return cb ? (byKey ? cb(i) : cb(v, i)) : v;
            });
        }
        var o = {};
        Object.keys(arr || {}).forEach(function (k) {
            var keep = cb ? (byKey ? cb(k) : cb(arr[k], k)) : arr[k];
            if (keep) o[k] = arr[k];
        });
        return o;
    }
    function array_reduce(arr, cb, initial) {
        var fn = _resolveCallable(cb);
        var vals = Array.isArray(arr) ? arr
            : Object.keys(arr || {}).map(function (k) { return arr[k]; });
        var acc = initial, started = arguments.length > 2;
        vals.forEach(function (v, i) {
            if (!started) { acc = v; started = true; return; }
            acc = fn(acc, v, i);
        });
        return acc;
    }
    function array_slice(arr, offset, len, preserve) {
        if (offset < 0) offset = Math.max(0, arr.length + offset);
        var r = arr.slice(offset, len === undefined || len === null ? undefined : offset + len);
        if (preserve && !Array.isArray(arr)) {
            var o = {}, keys = Object.keys(arr).slice(offset);
            keys.forEach(function (k, i) { if (i < r.length) o[k] = r[i]; });
            return o;
        }
        return r;
    }
    function in_array(needle, hay, strict) {
        for (var i = 0; i < (hay || []).length; i++) {
            if (strict ? hay[i] === needle : hay[i] == needle) return true;
        }
        return false;
    }
    function array_search(needle, hay, strict) {
        for (var i = 0; i < (hay || []).length; i++) {
            if (strict ? hay[i] === needle : hay[i] == needle) return i;
        }
        return false;
    }
    function array_sum(arr) {
        return array_values(arr || {}).reduce(function (a, b) { return a + (Number(b) || 0); }, 0);
    }
    function array_unique(arr) {
        var seen = {}, r = [];
        (arr || []).forEach(function (v) {
            var k = typeof v + ':' + String(v);
            if (!seen[k]) { seen[k] = 1; r.push(v); }
        });
        return r;
    }
    function array_flip(arr) {
        var o = {};
        (arr || []).forEach(function (v, i) { o[String(v)] = i; });
        return o;
    }
    function array_combine(keys, values) {
        var o = {};
        keys.forEach(function (k, i) { o[k] = values[i]; });
        return o;
    }
    function array_fill(start, num, value) {
        var i;
        if (start === 0) {
            var list = [];
            for (i = 0; i < num; i++) list.push(value);
            return list;
        }
        var o = {};
        for (i = 0; i < num; i++) o[String(start + i)] = value;
        return o;
    }
    function array_fill_keys(keys, value) {
        var o = {};
        keys.forEach(function (k) { o[k] = value; });
        return o;
    }
    function range(a, b, step) {
        var r = [], i;
        step = step || 1;
        if (typeof a === 'string' && typeof b === 'string' && a.length === 1) {
            for (i = a.charCodeAt(0); i <= b.charCodeAt(0); i += step) r.push(String.fromCharCode(i));
            return r;
        }
        if (a <= b) for (i = a; i <= b; i += step) r.push(i);
        else for (i = a; i >= b; i -= step) r.push(i);
        return r;
    }
    function array_key_exists(key, obj) { return obj !== null && obj !== undefined && key in obj; }
    function array_reverse(arr, preserve) {
        if (Array.isArray(arr) && !preserve) return arr.slice().reverse();
        var o = {};
        if (Array.isArray(arr)) {
            for (var i = arr.length - 1; i >= 0; i--) o[String(i)] = arr[i];
            return o;
        }
        Object.keys(arr || {}).reverse().forEach(function (k) { o[k] = arr[k]; });
        return o;
    }
    function array_chunk(arr, size) {
        var r = [];
        for (var i = 0; i < arr.length; i += size) r.push(arr.slice(i, i + size));
        return r;
    }
    function array_column(rows, col) {
        return rows.map(function (r) { return r && r[col]; });
    }
    function sort(arr) {
        if (Array.isArray(arr)) arr.sort(function (a, b) { return a > b ? 1 : a < b ? -1 : 0; });
        return true;
    }
    function rsort(arr) { sort(arr); arr.reverse(); return true; }
    function usort(arr, cb) { arr.sort(cb); return true; }
    function ksort(obj) {
        var keys = Object.keys(obj).sort(), o = {};
        keys.forEach(function (k) { o[k] = obj[k]; });
        Object.keys(obj).forEach(function (k) { delete obj[k]; });
        keys.forEach(function (k) { obj[k] = o[k]; });
        return true;
    }
    function array_walk(arr, cb) {
        (arr || []).forEach(function (v, i) { cb(v, i); });
        return true;
    }

    /* ------------------------------------------------------------------ */
    /* json / regex / url                                                 */
    /* ------------------------------------------------------------------ */
    /* PHP's defaults differ from JSON.stringify: "/" and every non-ASCII code
       unit are escaped unless the matching JSON_UNESCAPED_* flag is given, and
       the *_HEX flags escape < > & ' " inside strings. */
    function _json_string(s, flags) {
        var out = '';
        for (var i = 0; i < s.length; i++) {
            var ch = s.charAt(i), c = s.charCodeAt(i);
            if (ch === '"') { out += '\\"'; continue; }
            if (ch === '\\') { out += '\\\\'; continue; }
            if (ch === '\n') { out += '\\n'; continue; }
            if (ch === '\r') { out += '\\r'; continue; }
            if (ch === '\t') { out += '\\t'; continue; }
            if (ch === '\f') { out += '\\f'; continue; }
            if (ch === '\b') { out += '\\b'; continue; }
            if (ch === '/') { out += (flags & 64) ? '/' : '\\/'; continue; }
            if (ch === '<' && (flags & 1)) { out += '\\u003C'; continue; }
            if (ch === '>' && (flags & 1)) { out += '\\u003E'; continue; }
            if (ch === '&' && (flags & 2)) { out += '\\u0026'; continue; }
            if (ch === "'" && (flags & 4)) { out += '\\u0027'; continue; }
            if (c < 0x20) { out += '\\u' + ('000' + c.toString(16)).slice(-4); continue; }
            if (c < 0x80) { out += ch; continue; }
            if (flags & 256) { out += ch; continue; }
            out += '\\u' + ('000' + c.toString(16)).slice(-4);
        }
        return '"' + out + '"';
    }
    function _json_emit(v, flags, depth) {
        var pretty = (flags & 128) !== 0;
        var pad = pretty ? '    '.repeat(depth + 1) : '';
        var tail = pretty ? '\n' + '    '.repeat(depth) : '';
        if (v === null || v === undefined) return 'null';
        if (typeof v === 'boolean') return v ? 'true' : 'false';
        if (typeof v === 'number') return isFinite(v) ? String(v) : '0';
        if (typeof v === 'string') return _json_string(v, flags);
        if (typeof v !== 'object') return 'null';
        var isList = Array.isArray(v) && !(flags & 16);
        var keys = isList ? null : Object.keys(v);
        if (isList) {
            if (!v.length) return '[]';
            var items = v.map(function (x) { return _json_emit(x, flags, depth + 1); });
            return pretty ? '[\n' + pad + items.join(',\n' + pad) + tail + ']'
                          : '[' + items.join(',') + ']';
        }
        if (!keys.length) return '{}';
        var rows = keys.map(function (k) {
            return _json_string(String(k), flags) + (pretty ? ': ' : ':') +
                   _json_emit(v[k], flags, depth + 1);
        });
        return pretty ? '{\n' + pad + rows.join(',\n' + pad) + tail + '}'
                      : '{' + rows.join(',') + '}';
    }
    function json_encode(v, flags) {
        if (typeof flags !== 'number') flags = 0;
        try { return _json_emit(v, flags, 0); } catch (e) { return null; }
    }
    function json_decode(s, assoc) {
        try { return JSON.parse(s); } catch (e) { return null; }
    }

    function phpPatternToRegExp(pattern, flags) {
        if (pattern instanceof RegExp) return pattern;
        var p = String(pattern);
        var m = p.match(/^(.)[\s\S]*\1([gimsuyx]*)$/);
        if (!m) return new RegExp(p, flags || '');
        var body = p.substring(1, p.length - 1 - m[2].length);
        var fl = (m[2] || '') + (flags || '');
        fl = fl.replace(/[^gimsuy]/g, '');
        body = body.replace(/\\A/g, '^').replace(/\\z/g, '$');
        return new RegExp(body, fl);
    }
    function preg_match(pattern, subject, matches) {
        var re = phpPatternToRegExp(pattern, '');
        var m = re.exec(String(subject));
        if (!m) { if (matches) { } return 0; }
        if (matches) {
            for (var i = 0; i < m.length; i++) matches[i] = m[i] === undefined ? '' : m[i];
        }
        return 1;
    }
    function preg_match_all(pattern, subject, matches, flags) {
        var re = phpPatternToRegExp(pattern, 'g');
        var all = [], m, count = 0;
        while ((m = re.exec(String(subject))) !== null) {
            all.push(m.slice());
            count++;
            if (m.index === re.lastIndex) re.lastIndex++;
            if (count > 100000) break;
        }
        if (matches) {
            if (flags === 'PREG_SET_ORDER' || flags === 2) {
                all.forEach(function (row, i) { matches[i] = row; });
            } else {
                matches.length = 0;
                for (var g = 0; g < (all[0] ? all[0].length : 0); g++) {
                    matches[g] = all.map(function (row) { return row[g] === undefined ? '' : row[g]; });
                }
            }
        }
        return count;
    }
    function _expandRep(rep, m) {
        return String(rep).replace(/\$(\d+)|\\(\d+)/g, function (all, a, b) {
            var i = a !== undefined ? Number(a) : Number(b);
            return m[i] === undefined ? '' : m[i];
        });
    }
    function preg_replace(pattern, replacement, subject, limit) {
        var re = phpPatternToRegExp(pattern, 'g');
        var rep = String(replacement);
        var max = (limit === undefined || limit === null) ? -1 : Number(limit);
        function one(s) {
            s = String(s);
            if (max < 0) return s.replace(re, rep);
            var out = '', last = 0, n = 0, m;
            re.lastIndex = 0;
            while ((m = re.exec(s)) !== null) {
                if (n >= max) break;
                out += s.substring(last, m.index) + _expandRep(rep, m);
                last = m.index + m[0].length;
                n++;
                if (m[0].length === 0) re.lastIndex++;
            }
            return out + s.substring(last);
        }
        if (Array.isArray(subject)) return subject.map(one);
        if (typeof subject === 'object' && subject !== null) {
            var o = {};
            Object.keys(subject).forEach(function (k) { o[k] = one(subject[k]); });
            return o;
        }
        return one(subject);
    }
    function preg_split(pattern, subject, limit, flags) {
        var re = phpPatternToRegExp(pattern, 'g');
        var s = String(subject);
        if (limit === undefined || limit === null) limit = -1;
        if (flags === undefined || flags === null) flags = 0;
        var out = [], last = 0, n = 0, m;
        re.lastIndex = 0;
        while ((m = re.exec(s)) !== null) {
            if (limit > 0 && n >= limit - 1) break;
            out.push(s.substring(last, m.index));
            if (flags & 2) {
                for (var g = 1; g < m.length; g++) out.push(m[g] === undefined ? '' : m[g]);
            }
            last = m.index + m[0].length;
            n++;
            if (m[0].length === 0) re.lastIndex++;
            if (re.lastIndex > s.length) break;
        }
        out.push(s.substring(last));
        if (flags & 1) out = out.filter(function (x) { return x !== ''; });
        return out;
    }
    function preg_quote(s, delim) {
        var r = String(s).replace(/[.*+?^${}()|[\]\\\/]/g, '\\$&');
        return r;
    }

    function urlencode(s) {
        return encodeURIComponent(String(s === null || s === undefined ? '' : s))
            .replace(/!/g, '%21').replace(/'/g, '%27').replace(/\(/g, '%28')
            .replace(/\)/g, '%29').replace(/\*/g, '%2A').replace(/%20/g, '+');
    }
    function urldecode(s) {
        return decodeURIComponent(String(s).replace(/\+/g, ' '));
    }
    function http_build_query(obj, prefix) {
        var parts = [];
        var enc = function (k) { return encodeURIComponent(k).replace(/%20/g, '+'); };
        function walk(o, p) {
            Object.keys(o).forEach(function (k) {
                var key = p ? p + '[' + k + ']' : k;
                var v = o[k];
                if (v !== null && typeof v === 'object') walk(v, key);
                else parts.push(enc(key) + '=' + enc(v === null || v === undefined ? '' : v));
            });
        }
        walk(obj || {}, prefix || '');
        return parts.join('&');
    }
    function parse_url(u) {
        var m = String(u).match(/^(?:([a-z][a-z0-9+.-]*):)?(?:\/\/([^\/?#]*))?([^?#]*)(?:\?([^#]*))?(?:#(.*))?$/i);
        if (!m) return false;
        var r = {};
        if (m[1]) r.scheme = m[1];
        if (m[2]) {
            var auth = m[2], at = auth.lastIndexOf('@');
            if (at >= 0) {
                var ui = auth.substring(0, at), colon = ui.indexOf(':');
                if (colon >= 0) { r.user = ui.substring(0, colon); r.pass = ui.substring(colon + 1); }
                else r.user = ui;
                auth = auth.substring(at + 1);
            }
            var hp = auth.split(':');
            r.host = hp[0];
            if (hp[1]) r.port = Number(hp[1]);
        }
        if (m[3]) r.path = m[3];
        if (m[4] !== undefined) r.query = m[4];
        if (m[5] !== undefined) r.fragment = m[5];
        return r;
    }

    /* build $_GET / $_POST from "a[b][]=1" style keys */
    function assignNested(root, key, value) {
        var m = String(key).match(/^([^\[]*)((?:\[[^\]]*\])*)$/);
        if (!m || !m[2]) { root[key] = value; return; }
        var segs = [], re = /\[([^\]]*)\]/g, t;
        while ((t = re.exec(m[2])) !== null) segs.push(t[1]);
        var holder = root, name = m[1];
        for (var i = 0; i < segs.length; i++) {
            var seg = segs[i], last = (i === segs.length - 1);
            var idx = /^\d+$/.test(seg) ? Number(seg) : -1;
            if (seg === '') {
                if (!Array.isArray(holder[name])) holder[name] = [];
                if (last) { holder[name].push(value); return; }
                holder = holder[name];
                name = holder.length;
                holder[name] = {};
            } else if (idx >= 0) {
                if (!Array.isArray(holder[name])) holder[name] = [];
                if (last) { holder[name][idx] = value; return; }
                holder = holder[name];
                name = idx;
                if (typeof holder[name] !== 'object' || holder[name] === null) holder[name] = {};
            } else {
                if (typeof holder[name] !== 'object' || holder[name] === null ||
                    Array.isArray(holder[name])) holder[name] = {};
                if (last) { holder[name][seg] = value; return; }
                holder = holder[name];
                name = seg;
            }
        }
        holder[name] = value;
    }
    function parse_str(str) {
        var o = {};
        if (!str) return o;
        String(str).split('&').forEach(function (pair) {
            if (!pair) return;
            var i = pair.indexOf('=');
            var k = i < 0 ? pair : pair.substring(0, i);
            var v = i < 0 ? '' : pair.substring(i + 1);
            try { k = urldecode(k); v = urldecode(v); } catch (e) { }
            assignNested(o, k, v);
        });
        return o;
    }

    /* ------------------------------------------------------------------ */
    /* filesystem                                                         */
    /* ------------------------------------------------------------------ */
    function file_get_contents(path) {
        if (/^https?:\/\//i.test(String(path))) {
            var hr = J.httpFetch(String(path), 'GET', '', '', 10000);
            return hr === false ? false : hr.body;
        }
        var r = J.readFile(String(path));
        return r === null ? false : r;
    }
    function file_put_contents(path, data, flags) {
        if (Array.isArray(data)) data = data.join('');
        if (flags && (Number(flags) & 8))
            return J.appendFile(String(path), String(data));
        return J.writeFile(String(path), String(data));
    }
    function file_exists(path) { return J.exists(String(path)); }
    function is_file(path) { return J.isFile(String(path)); }
    function is_dir(path) { return J.isDir(String(path)); }
    function filesize(path) { var s = J.size(String(path)); return s < 0 ? false : s; }
    function filemtime(path) { var t = J.mtime(String(path)); return t === 0 ? false : t; }
    function unlink(path) { return J.unlink(String(path)); }
    function is_uploaded_file(path) { return J.isUpload(String(path)); }
    function move_uploaded_file(from, to) {
        if (!is_uploaded_file(from)) return false;
        return rename(String(from), String(to));
    }
    function rename(a, b) { return J.rename(String(a), String(b)); }
    function copy(a, b) { return J.copy(String(a), String(b)); }
    function mkdir(path) { return J.mkdir(String(path)); }
    function rmdir(path) { return J.rmdir(String(path)); }
    function scandir(path) { return J.scandir(String(path)); }
    function realpath(path) { return J.realpath(String(path)); }
    function getcwd() { return J.getcwd(); }
    function chdir(path) { return J.chdir(String(path)); }
    function tempnam(dir, prefix) { return J.tempnam(dir || '', prefix || 'tmp'); }
    function sys_get_temp_dir() { return J.tempDir(); }
    function basename(path, suffix) {
        var b = String(path).replace(/[\/\\]+$/, '').split(/[\/\\]/).pop();
        if (suffix && b.slice(-suffix.length) === suffix) b = b.slice(0, -suffix.length);
        return b;
    }
    function dirname(path, levels) {
        levels = levels || 1;
        var p = String(path).replace(/[\/\\]+$/, '');
        for (var i = 0; i < levels; i++) {
            var idx = Math.max(p.lastIndexOf('/'), p.lastIndexOf('\\'));
            if (idx <= 0) return idx === 0 ? '/' : '.';
            p = p.substring(0, idx);
        }
        return p;
    }
    function pathinfo(path) {
        var b = basename(path);
        var dot = b.lastIndexOf('.');
        var ext = dot > 0 ? b.substring(dot + 1) : '';
        return {
            dirname: dirname(path),
            basename: b,
            extension: ext,
            filename: dot > 0 ? b.substring(0, dot) : b
        };
    }
    function glob(pattern) {
        var dir = dirname(pattern), pat = basename(pattern);
        var re = new RegExp('^' + pat.replace(/[.+^${}()|[\]\\]/g, '\\$&')
            .replace(/\*/g, '.*').replace(/\?/g, '.') + '$');
        try {
            return scandir(dir).filter(function (n) { return n !== '.' && n !== '..' && re.test(n); })
                .map(function (n) { return (dir === '.' ? '' : dir + '/') + n; });
        } catch (e) { return []; }
    }
    function file(path, flags) {
        var c = file_get_contents(path);
        if (c === false) return false;
        var lines = c.match(/[^\n]*\n|[^\n]+/g) || [];
        if (lines.length && lines[lines.length - 1] === '') lines.pop();
        if (flags && (Number(flags) & 2)) lines = lines.map(function (l) { return l.replace(/\r?\n$/, ''); });
        if (flags && (Number(flags) & 4)) lines = lines.filter(function (l) { return l.replace(/\r?\n$/, '') !== ''; });
        return lines;
    }
    function readfile(path) {
        var c = file_get_contents(path);
        if (c === false) return false;
        echo(c);
        return c.length;
    }
    function fpassthru(h) {
        var total = 0, chunk;
        while ((chunk = J.fread(h, 8192)) !== null) { echo(chunk); total += chunk.length; }
        return total;
    }
    function rewind(h) { return J.fseek(h, 0, 0); }
    function fgets(h) {
        var s = '';
        while (true) {
            var c = J.fread(h, 1);
            if (c === null) return s === '' ? false : s;
            s += c;
            if (c === '\n') return s;
        }
    }
    function fputs(h, s) { return J.fwrite(h, s); }

    /* ------------------------------------------------------------------ */
    /* date / time                                                        */
    /* ------------------------------------------------------------------ */
    function time() { return Math.floor(Date.now() / 1000); }
    function microtime(asFloat) {
        var t = Date.now() / 1000;
        if (asFloat) return t;
        var frac = t - Math.floor(t);
        return frac.toFixed(8) + ' ' + Math.floor(t);
    }
    function pad2(n) { return (n < 10 ? '0' : '') + n; }
    var DAYS = ['Sunday', 'Monday', 'Tuesday', 'Wednesday', 'Thursday', 'Friday', 'Saturday'];
    var MONTHS = ['January', 'February', 'March', 'April', 'May', 'June', 'July',
        'August', 'September', 'October', 'November', 'December'];
    var MONTHS_SHORT = ['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep',
        'Oct', 'Nov', 'Dec'];

    /* ---- timezone support ------------------------------------------------
       PHP resolves zone identifiers against the system tz database, which does
       not exist on Windows.  JHP therefore carries a compact table: standard
       offset, abbreviation, and - for the zones that still observe it - the
       daylight saving rule.  An identifier outside the table is rejected by
       date_default_timezone_set(), just like PHP rejects an unknown one. */
    var TZ_DB = {
        'UTC': { std: 0, abbr: 'UTC' },
        'Etc/UTC': { std: 0, abbr: 'UTC' },
        'Etc/GMT': { std: 0, abbr: 'GMT' },
        'GMT': { std: 0, abbr: 'GMT' },
        'Europe/London': { std: 0, abbr: 'GMT', dst: 'eu', dstAbbr: 'BST' },
        'Europe/Dublin': { std: 0, abbr: 'GMT', dst: 'eu', dstAbbr: 'IST' },
        'Europe/Lisbon': { std: 0, abbr: 'WET', dst: 'eu', dstAbbr: 'WEST' },
        'Europe/Paris': { std: 60, abbr: 'CET', dst: 'eu', dstAbbr: 'CEST' },
        'Europe/Berlin': { std: 60, abbr: 'CET', dst: 'eu', dstAbbr: 'CEST' },
        'Europe/Madrid': { std: 60, abbr: 'CET', dst: 'eu', dstAbbr: 'CEST' },
        'Europe/Rome': { std: 60, abbr: 'CET', dst: 'eu', dstAbbr: 'CEST' },
        'Europe/Amsterdam': { std: 60, abbr: 'CET', dst: 'eu', dstAbbr: 'CEST' },
        'Europe/Brussels': { std: 60, abbr: 'CET', dst: 'eu', dstAbbr: 'CEST' },
        'Europe/Vienna': { std: 60, abbr: 'CET', dst: 'eu', dstAbbr: 'CEST' },
        'Europe/Warsaw': { std: 60, abbr: 'CET', dst: 'eu', dstAbbr: 'CEST' },
        'Europe/Stockholm': { std: 60, abbr: 'CET', dst: 'eu', dstAbbr: 'CEST' },
        'Europe/Zurich': { std: 60, abbr: 'CET', dst: 'eu', dstAbbr: 'CEST' },
        'Europe/Athens': { std: 120, abbr: 'EET', dst: 'eu', dstAbbr: 'EEST' },
        'Europe/Helsinki': { std: 120, abbr: 'EET', dst: 'eu', dstAbbr: 'EEST' },
        'Europe/Kiev': { std: 120, abbr: 'EET', dst: 'eu', dstAbbr: 'EEST' },
        'Europe/Istanbul': { std: 180, abbr: 'TRT' },
        'Europe/Moscow': { std: 180, abbr: 'MSK' },
        'Africa/Cairo': { std: 120, abbr: 'EET' },
        'Africa/Johannesburg': { std: 120, abbr: 'SAST' },
        'Africa/Lagos': { std: 60, abbr: 'WAT' },
        'Africa/Nairobi': { std: 180, abbr: 'EAT' },
        'Asia/Jerusalem': { std: 120, abbr: 'IST', dst: 'il', dstAbbr: 'IDT' },
        'Asia/Dubai': { std: 240, abbr: 'GST' },
        'Asia/Karachi': { std: 300, abbr: 'PKT' },
        'Asia/Kolkata': { std: 330, abbr: 'IST' },
        'Asia/Calcutta': { std: 330, abbr: 'IST' },
        'Asia/Dhaka': { std: 360, abbr: 'BST' },
        'Asia/Bangkok': { std: 420, abbr: 'ICT' },
        'Asia/Jakarta': { std: 420, abbr: 'WIB' },
        'Asia/Singapore': { std: 480, abbr: 'SGT' },
        'Asia/Kuala_Lumpur': { std: 480, abbr: 'MYT' },
        'Asia/Shanghai': { std: 480, abbr: 'CST' },
        'Asia/Chongqing': { std: 480, abbr: 'CST' },
        'Asia/Harbin': { std: 480, abbr: 'CST' },
        'Asia/Hong_Kong': { std: 480, abbr: 'HKT' },
        'Asia/Macau': { std: 480, abbr: 'CST' },
        'Asia/Taipei': { std: 480, abbr: 'CST' },
        'PRC': { std: 480, abbr: 'CST' },
        'Asia/Tokyo': { std: 540, abbr: 'JST' },
        'Asia/Seoul': { std: 540, abbr: 'KST' },
        'Australia/Perth': { std: 480, abbr: 'AWST' },
        'Australia/Adelaide': { std: 570, abbr: 'ACST', dst: 'au', dstAbbr: 'ACDT' },
        'Australia/Brisbane': { std: 600, abbr: 'AEST' },
        'Australia/Sydney': { std: 600, abbr: 'AEST', dst: 'au', dstAbbr: 'AEDT' },
        'Australia/Melbourne': { std: 600, abbr: 'AEST', dst: 'au', dstAbbr: 'AEDT' },
        'Pacific/Auckland': { std: 720, abbr: 'NZST', dst: 'nz', dstAbbr: 'NZDT' },
        'America/Sao_Paulo': { std: -180, abbr: 'BRT' },
        'America/Argentina/Buenos_Aires': { std: -180, abbr: 'ART' },
        'America/New_York': { std: -300, abbr: 'EST', dst: 'us', dstAbbr: 'EDT' },
        'America/Toronto': { std: -300, abbr: 'EST', dst: 'us', dstAbbr: 'EDT' },
        'America/Chicago': { std: -360, abbr: 'CST', dst: 'us', dstAbbr: 'CDT' },
        'America/Mexico_City': { std: -360, abbr: 'CST', dst: 'us', dstAbbr: 'CDT' },
        'America/Denver': { std: -420, abbr: 'MST', dst: 'us', dstAbbr: 'MDT' },
        'America/Phoenix': { std: -420, abbr: 'MST' },
        'America/Los_Angeles': { std: -480, abbr: 'PST', dst: 'us', dstAbbr: 'PDT' },
        'America/Vancouver': { std: -480, abbr: 'PST', dst: 'us', dstAbbr: 'PDT' },
        'America/Anchorage': { std: -540, abbr: 'AKST', dst: 'us', dstAbbr: 'AKDT' },
        'Pacific/Honolulu': { std: -600, abbr: 'HST' }
    };
    var TZ_NAMES = {};
    for (var _tz in TZ_DB) TZ_NAMES[String(_tz).toLowerCase()] = _tz;

    function _tzLookup(name) {
        var key = String(name).trim();
        var canon = TZ_NAMES[key.toLowerCase()];
        if (!canon && /^[+-]\d{2}:?\d{2}$/.test(key)) {
            /* "+08:00" style offsets are accepted by PHP as well */
            var sign = key.charAt(0) === '-' ? -1 : 1;
            var body = key.substring(1).replace(':', '');
            var mins = Number(body.substring(0, 2)) * 60 + Number(body.substring(2, 4));
            return { std: sign * mins, abbr: key };
        }
        return canon ? TZ_DB[canon] : null;
    }
    function _tzDefault() {
        var want = G.__jhp_timezone;
        if (want) { var z = _tzLookup(want); if (z) return { name: want, zone: z }; }
        var ini = ini_get('date.timezone');
        if (ini !== false && ini) { var z2 = _tzLookup(ini); if (z2) return { name: ini, zone: z2 }; }
        return { name: 'UTC', zone: TZ_DB['UTC'] };
    }

    function _dim(year, mon) { return new Date(Date.UTC(year, mon, 0)).getUTCDate(); }
    function _nthWeekday(year, mon, weekday, n) {
        var first = new Date(Date.UTC(year, mon - 1, 1)).getUTCDay();
        var day = 1 + ((weekday - first + 7) % 7) + (n - 1) * 7;
        var dim = _dim(year, mon);
        while (day > dim) day -= 7;
        return day;
    }
    function _lastWeekday(year, mon, weekday) {
        var dim = _dim(year, mon);
        var last = new Date(Date.UTC(year, mon - 1, dim)).getUTCDay();
        return dim - ((last - weekday + 7) % 7);
    }
    /* seconds east of UTC for zone [z] at unix time [ts] */
    function _zoneOffsetAt(z, ts) {
        var std = z.std * 60;
        if (!z.dst) return std;
        var day = z.std + 60;              /* daylight offset, in minutes */
        var year = new Date(ts * 1000).getUTCFullYear();
        var start, end;
        if (z.dst === 'us') {
            start = Date.UTC(year, 2, _nthWeekday(year, 3, 0, 2), 2) / 1000 - std;
            end = Date.UTC(year, 10, _nthWeekday(year, 11, 0, 1), 2) / 1000 - day * 60;
            return (ts >= start && ts < end) ? day * 60 : std;
        }
        if (z.dst === 'eu') {
            start = Date.UTC(year, 2, _lastWeekday(year, 3, 0), 1) / 1000;
            end = Date.UTC(year, 9, _lastWeekday(year, 10, 0), 1) / 1000;
            return (ts >= start && ts < end) ? day * 60 : std;
        }
        if (z.dst === 'au') {
            start = Date.UTC(year, 9, _nthWeekday(year, 10, 0, 1), 2) / 1000 - std;
            end = Date.UTC(year, 3, _nthWeekday(year, 4, 0, 1), 3) / 1000 - day * 60;
            return (ts >= start || ts < end) ? day * 60 : std;
        }
        if (z.dst === 'nz') {
            start = Date.UTC(year, 8, _lastWeekday(year, 9, 0), 2) / 1000 - std;
            end = Date.UTC(year, 3, _nthWeekday(year, 4, 0, 1), 3) / 1000 - day * 60;
            return (ts >= start || ts < end) ? day * 60 : std;
        }
        if (z.dst === 'il') {
            start = Date.UTC(year, 2, _lastWeekday(year, 3, 5), 2) / 1000 - std;
            end = Date.UTC(year, 9, _lastWeekday(year, 10, 0), 2) / 1000 - day * 60;
            return (ts >= start && ts < end) ? day * 60 : std;
        }
        return std;
    }
    /* wall-clock fields for [ts] in zone [z]; [utc] forces UTC semantics */
    function _dateParts(ts, utc) {
        var d;
        if (utc) d = { name: 'UTC', zone: TZ_DB['UTC'] };
        else d = _tzDefault();
        var off = utc ? 0 : _zoneOffsetAt(d.zone, ts);
        var local = new Date((ts + off) * 1000);
        var Y = local.getUTCFullYear(), m = local.getUTCMonth() + 1, day = local.getUTCDate();
        return {
            Y: Y, m: m, d: day,
            H: local.getUTCHours(), i: local.getUTCMinutes(), s: local.getUTCSeconds(),
            w: local.getUTCDay(),
            yday: Math.floor((Date.UTC(Y, m - 1, day) - Date.UTC(Y, 0, 1)) / 86400000),
            off: off,
            isDst: (off !== (utc ? 0 : d.zone.std * 60)) ? 1 : 0,
            abbr: utc ? 'UTC' : (off === d.zone.std * 60 ? d.zone.abbr : (d.zone.dstAbbr || d.zone.abbr)),
            name: utc ? 'UTC' : d.name
        };
    }
    /* the instant whose wall clock reads [y-m-d h:i:s] in the default zone */
    function _wallToTs(y, mo, d, h, mi, s) {
        var wall = Date.UTC(y, mo - 1, d, h, mi, s) / 1000;
        var zone = _tzDefault().zone;
        var off = _zoneOffsetAt(zone, wall);
        var ts = wall - off;
        var off2 = _zoneOffsetAt(zone, ts);
        if (off2 !== off) ts = wall - off2;
        return ts;
    }
    function fmtDate(fmt, ts, utc) {
        var stamp = ts === undefined ? Math.floor(Date.now() / 1000) : Math.floor(Number(ts));
        var p = _dateParts(stamp, utc);
        var Y = p.Y, m = p.m, day = p.d, H = p.H, i = p.i, s = p.s, w = p.w;
        var r = '';
        for (var k = 0; k < fmt.length; k++) {
            var c = fmt[k];
            switch (c) {
            case 'd': r += pad2(day); break;
            case 'D': r += DAYS[w].substring(0, 3); break;
            case 'j': r += day; break;
            case 'l': r += DAYS[w]; break;
            case 'N': r += (w === 0 ? 7 : w); break;
            case 'S': r += (day === 1 || day === 21 || day === 31) ? 'st'
                        : (day === 2 || day === 22) ? 'nd'
                        : (day === 3 || day === 23) ? 'rd' : 'th'; break;
            case 'w': r += w; break;
            case 'z': r += p.yday; break;
            case 'W': r += pad2(_isoWeek(Y, m, day)); break;
            case 'F': r += MONTHS[m - 1]; break;
            case 'm': r += pad2(m); break;
            case 'M': r += MONTHS_SHORT[m - 1]; break;
            case 'n': r += m; break;
            case 't': r += _dim(Y, m); break;
            case 'L': r += ((Y % 4 === 0 && Y % 100 !== 0) || Y % 400 === 0) ? '1' : '0'; break;
            case 'o': r += _isoYear(Y, m, day); break;
            case 'Y': r += Y; break;
            case 'y': r += pad2(Y % 100); break;
            case 'a': r += H < 12 ? 'am' : 'pm'; break;
            case 'A': r += H < 12 ? 'AM' : 'PM'; break;
            case 'g': r += (H % 12 === 0 ? 12 : H % 12); break;
            case 'G': r += H; break;
            case 'h': r += pad2(H % 12 === 0 ? 12 : H % 12); break;
            case 'H': r += pad2(H); break;
            case 'i': r += pad2(i); break;
            case 's': r += pad2(s); break;
            case 'u': r += '000000'; break;
            case 'v': r += '000'; break;
            case 'e': r += p.name; break;
            case 'I': r += p.isDst; break;
            case 'O': r += _offText(p.off, false); break;
            case 'P': r += _offText(p.off, true); break;
            case 'T': r += p.abbr; break;
            case 'Z': r += p.off; break;
            case 'c': r += fmtDate('Y-m-d\\TH:i:sP', stamp, utc); break;
            case 'r': r += fmtDate('D, d M Y H:i:s O', stamp, utc); break;
            case 'U': r += stamp; break;
            case '\\': k++; if (k < fmt.length) r += fmt[k]; break;
            default: r += c;
            }
        }
        return r;
    }
    function _offText(off, colon) {
        var sign = off >= 0 ? '+' : '-';
        var a = Math.abs(off);
        return sign + pad2(Math.floor(a / 3600)) + (colon ? ':' : '') + pad2(Math.floor(a % 3600 / 60));
    }
    /* ISO-8601 week number / week-based year */
    function _isoWeek(y, m, d) {
        var target = new Date(Date.UTC(y, m - 1, d));
        var dayNum = (target.getUTCDay() + 6) % 7;      /* Monday = 0 */
        target.setUTCDate(target.getUTCDate() - dayNum + 3);   /* Thursday of this week */
        var firstThu = new Date(Date.UTC(target.getUTCFullYear(), 0, 4));
        return 1 + Math.round((target - firstThu) / 604800000
                              - ((firstThu.getUTCDay() + 6) % 7 - 3) / 7);
    }
    function _isoYear(y, m, d) {
        var target = new Date(Date.UTC(y, m - 1, d));
        var dayNum = (target.getUTCDay() + 6) % 7;
        target.setUTCDate(target.getUTCDate() - dayNum + 3);
        return target.getUTCFullYear();
    }
    function date(fmt, ts) { return fmtDate(fmt, ts, false); }
    function gmdate(fmt, ts) { return fmtDate(fmt, ts, true); }
    function mktime(h, mi, s, mon, day, year) {
        return Math.floor(_wallToTs(Number(year), Number(mon), Number(day),
                                    Number(h), Number(mi), Number(s)));
    }
    function strtotime(text, now) {
        var base = now === undefined ? Math.floor(Date.now() / 1000) : Math.floor(Number(now));
        var s = String(text).trim().toLowerCase();
        if (s === 'now' || s === '') return base;
        if (s.charAt(0) === '@') return parseInt(s.substring(1), 10);
        if (s === 'tomorrow') return _wallToTs.apply(null, _shiftDay(base, 1));
        if (s === 'yesterday') return _wallToTs.apply(null, _shiftDay(base, -1));
        var m = s.match(/^([+-]?\d+)\s*(second|minute|hour|day|week|month|year)s?$/);
        if (m) {
            var n = parseInt(m[1], 10);
            var unit = { second: 1, minute: 60, hour: 3600, day: 86400,
                         week: 604800, month: 2592000, year: 31536000 }[m[2]];
            return base + n * unit;
        }
        var iso = s.match(/^(\d{4})-(\d{1,2})-(\d{1,2})(?:[ t](\d{1,2}):(\d{2})(?::(\d{2}))?)?\s*(.*)$/);
        if (iso) {
            var ts = _wallToTs(Number(iso[1]), Number(iso[2]), Number(iso[3]),
                               Number(iso[4] || 0), Number(iso[5] || 0), Number(iso[6] || 0));
            var rest = (iso[7] || '').trim();
            var unitMs = { second: 1000, minute: 60000, hour: 3600000,
                           day: 86400000, week: 604800000 };
            var rel = /([+-]?\d+)\s*(second|minute|hour|day|week)s?/g, rm;
            var t2 = ts * 1000;
            while ((rm = rel.exec(rest)) !== null) t2 += parseInt(rm[1], 10) * unitMs[rm[2]];
            return Math.floor(t2 / 1000);
        }
        var t = Date.parse(text);
        return isNaN(t) ? false : Math.floor(t / 1000);
    }
    /* [base] shifted by [days] expressed as wall-clock fields, so "tomorrow"
       keeps the same local time across a DST change */
    function _shiftDay(base, days) {
        var p = _dateParts(base + days * 86400, false);
        return [p.Y, p.m, p.d, p.H, p.i, p.s];
    }
    function date_default_timezone_set(tz) {
        var name = String(tz);
        var z = _tzLookup(name);
        if (!z) return false;
        var canon = TZ_NAMES[name.trim().toLowerCase()] || name;
        G.__jhp_timezone = canon;
        return true;
    }
    function date_default_timezone_get() {
        var d = _tzDefault();
        return d.name;
    }
    function sleep(sec) { J.sleep(Number(sec) * 1000); return 0; }
    function usleep(us) { J.sleep(Number(us) / 1000); return null; }
    function checkdate(m, d, y) {
        m = Number(m); d = Number(d); y = Number(y);
        return m >= 1 && m <= 12 && d >= 1 && d <= _dim(y, m);
    }

    /* ------------------------------------------------------------------ */
    /* http                                                               */
    /* ------------------------------------------------------------------ */
    function header(line, replace) {
        var s = String(line);
        var i = s.indexOf(':');
        if (i < 0) {
            if (/^\s*HTTP\//.test(s)) {
                var mm = s.match(/\s(\d{3})(\s|$)/);
                if (mm) { J.status(Number(mm[1])); G.__jhp_status = Number(mm[1]); }
                return true;
            }
            return false;
        }
        var name = s.substring(0, i).trim();
        var value = s.substring(i + 1).trim();
        /* PHP turns a bare Location: into a 302 */
        if (name.toLowerCase() === 'location' && !G.__jhp_status) {
            J.status(302);
            G.__jhp_status = 302;
        }
        return J.header(name, value);
    }
    function headers_sent() { return J.headersSent(); }
    function http_response_code(code) {
        if (code === undefined) return G.__jhp_status || 200;
        G.__jhp_status = code;
        J.status(code);
        return code;
    }
    function cookieOpts(expire, path, domain, secure, httponly) {
        if (expire && typeof expire === 'object') {
            var o = expire;
            return { e: Number(o.expires || 0), p: o.path || '/', d: o.domain || '',
                     s: !!o.secure, h: !!o.httponly, ss: o.samesite || '' };
        }
        return { e: typeof expire === 'number' ? expire : 0, p: path || '/', d: domain || '',
                 s: !!secure, h: !!httponly, ss: '' };
    }
    function formatCookie(name, val, o) {
        var c = String(name) + '=' + val;
        if (o.e > 0) c += '; Expires=' + new Date(o.e * 1000).toUTCString();
        c += '; Path=' + o.p;
        if (o.d) c += '; Domain=' + o.d;
        if (o.s) c += '; Secure';
        if (o.h) c += '; HttpOnly';
        if (o.ss) c += '; SameSite=' + o.ss;
        return J.header('Set-Cookie', c);
    }
    function setcookie(name, value, expire, path, domain, secure, httponly) {
        return formatCookie(name, encodeURIComponent(String(value === undefined ? '' : value)),
                            cookieOpts(expire, path, domain, secure, httponly));
    }
    function setrawcookie(name, value, expire, path, domain, secure, httponly) {
        return formatCookie(name, String(value === undefined ? '' : value),
                            cookieOpts(expire, path, domain, secure, httponly));
    }
    function getallheaders() {
        var o = {};
        var server = G.$_SERVER || {};
        Object.keys(server).forEach(function (k) {
            if (k.indexOf('HTTP_') === 0)
                o[k.substring(5).toLowerCase().replace(/(^|-)([a-z])/g, function (_, d, c) {
                    return (d ? '-' : '') + c.toUpperCase();
                })] = server[k];
        });
        return o;
    }
    function jhp_uname(mode) {
        var u = J.uname();
        if (mode === 's') return u.sysname;
        if (mode === 'r') return u.release;
        if (mode === 'm') return u.machine;
        if (mode === 'n') return 'jhp';
        return u.sysname + ' ' + u.machine + ' ' + u.release;
    }

    /* ------------------------------------------------------------------ */
    /* sessions (file based, like PHP's default handler)                  */
    /* ------------------------------------------------------------------ */
    var sessId = null, sessData = null, sessDirty = false;

    function sessionSavePath() {
        var p = J.ini('jhp.session.save_path');
        if (!p) p = J.tempDir();
        return p;
    }
    function sessionFile(id) {
        var sep = (sessionSavePath().slice(-1) === '/' || sessionSavePath().slice(-1) === '\\') ? '' : '/';
        return sessionSavePath() + sep + 'jhp-sess-' + id;
    }
    function session_start() {
        if (sessData) return true;
        var name = J.ini('jhp.session.name') || 'JHPSESSID';
        var cookie = G.$_COOKIE || {};
        var id = cookie[name];
        var fresh = !id || !/^[A-Za-z0-9]{16,64}$/.test(id);
        if (fresh) {
            id = J.randomHex(16);
            var lifetime = Number(J.ini('jhp.session.cookie_lifetime') || 0);
            setcookie(name, id, lifetime > 0 ? Math.floor(Date.now() / 1000) + lifetime : 0, '/');
        }
        sessId = id;
        var raw = J.readFile(sessionFile(id));
        try { sessData = raw ? JSON.parse(raw) : {}; } catch (e) { sessData = {}; }
        if (!sessData || typeof sessData !== 'object') sessData = {};
        G.$_SESSION = sessData;
        return true;
    }
    function session_id(id) {
        if (id !== undefined) { sessId = String(id); return sessId; }
        return sessId || '';
    }
    function session_write_close() {
        if (!sessData || !sessId) return true;
        try { J.writeFile(sessionFile(sessId), JSON.stringify(sessData)); } catch (e) { }
        sessDirty = false;
        return true;
    }
    function session_status() {
        if (!sessData) return 1;      /* PHP_SESSION_NONE */
        return 2;                     /* PHP_SESSION_ACTIVE */
    }
    function session_destroy() {
        if (sessId) { J.unlink(sessionFile(sessId)); }
        sessData = null;
        G.$_SESSION = {};
        return true;
    }
    function session_unset() {
        if (sessData) Object.keys(sessData).forEach(function (k) { delete sessData[k]; });
        return true;
    }
    function session_regenerate_id() {
        var id = J.randomHex(16);
        if (sessId) J.unlink(sessionFile(sessId));
        sessId = id;
        var name = J.ini('jhp.session.name') || 'JHPSESSID';
        setcookie(name, id, 0, '/');
        session_write_close();
        return true;
    }

    /* ------------------------------------------------------------------ */
    /* misc                                                               */
    /* ------------------------------------------------------------------ */
    function exit_(code) {
        var e = { __jhpExit: true, code: typeof code === 'number' ? code : (code ? 1 : 0) };
        throw e;
    }
    function die_(code) { exit_(code); }

    function getenv(name) {
        var v = J.getenv(String(name));
        return v === undefined ? false : v;
    }
    function putenv(s) {
        var i = String(s).indexOf('=');
        if (i < 0) return false;
        return J.setenv(String(s).substring(0, i), String(s).substring(i + 1));
    }
    function memory_get_usage() {
        var m = J.memory();
        return m.memory_used_size;
    }
    function memory_get_peak_usage() {
        var m = J.memory();
        return m.malloc_size;
    }
    function md5_(s) { return J.md5(String(s)); }
    function sha1_(s) { return J.sha1(String(s)); }
    function crc32_(s) { return J.crc32(String(s)); }
    function base64_encode(s) { return J.base64Encode(String(s)); }
    function base64_decode(s, strict) {
        s = String(s);
        if (strict) {
            var t = s.replace(/\s+/g, '');
            if (!/^[A-Za-z0-9+\/]*={0,2}$/.test(t) || t.length % 4 === 1) return false;
        }
        return J.base64Decode(s);
    }
    function hash(algo, data) {
        algo = String(algo).toLowerCase().replace(/-/g, '');
        if (algo === 'md5') return J.md5(String(data));
        if (algo === 'sha1') return J.sha1(String(data));
        if (algo === 'sha256') return J.sha256(String(data));
        if (algo === 'sha512') return J.sha512(String(data));
        return false;                      /* sha384/sha224 are not built in */
    }
    function hash_hmac(algo, data, key) {
        algo = String(algo).toLowerCase().replace(/-/g, '');
        if (algo === 'md5') return J.hmacMd5(String(key), String(data));
        if (algo === 'sha1') return J.hmacSha1(String(key), String(data));
        if (algo === 'sha256') return J.hmacSha256(String(key), String(data));
        return false;
    }
    function random_int(min, max) {
        min = Math.ceil(min); max = Math.floor(max);
        return Math.floor(Math.random() * (max - min + 1)) + min;
    }
    function random_bytes(n) {
        var hex = J.randomHex(n);            /* n random bytes -> 2n hex chars */
        return hex2bin(hex.substring(0, n * 2));
    }
    function uniqid(prefix, moreEntropy) {
        var s = (prefix || '') + Date.now().toString(16);
        if (moreEntropy) s += J.randomHex(4);
        return s;
    }
    function password_hash(pw, algo, opts) {
        var cost = (opts && opts.cost) || 10000;
        var salt = J.randomHex(8);
        var h = J.sha256(String(pw) + salt);
        return '$jhp$' + cost + '$' + salt + '$' + h;
    }
    function password_verify(pw, hash) {
        var parts = String(hash).split('$');
        if (parts.length < 5) return false;
        var salt = parts[3];
        return J.sha256(String(pw) + salt) === parts[4];
    }
    function error_log(msg, type, dest) {
        J.log(3, String(msg));
        return true;
    }
    function trigger_error(msg, level) {
        level = level === undefined ? 1024 : Number(level);
        var file = (G.$_SERVER && G.$_SERVER.SCRIPT_FILENAME) || '';
        _lastError = { type: level, message: String(msg), file: file, line: 0 };
        var handled = false, i;
        for (i = _errorHandlers.length - 1; i >= 0 && !handled; i--)
            handled = _errorHandlers[i](level, String(msg), file, 0) !== false;
        if (!handled)
            J.log(level === 256 ? 1 : 2, String(msg));
        return true;
    }
    function function_exists(name) {
        var n = String(name);
        return typeof userFuncs[n] === 'function' || typeof G[n] === 'function';
    }
    function extension_loaded(name) {
        return Array.isArray(G.__jhp_extensions) && G.__jhp_extensions.indexOf(String(name)) >= 0;
    }
    function get_loaded_extensions() { return Array.isArray(G.__jhp_extensions) ? G.__jhp_extensions.slice() : []; }
    function flush_() { J.flush(); }

    /* runtime include (only used for dynamic paths; literal ones are inlined) */
    function include_(path) { return J.include(String(path)) ? 1 : 0; }
    function include_once_(path) { return include_(path); }
    function require_(path) {
        var r = include_(path);
        if (!r) throw new Error('require(): failed opening required \'' + path + '\'');
        return r;
    }
    function require_once_(path) { return require_(path); }

    /* ------------------------------------------------------------------ */
    /* boot: build superglobals                                           */
    /* ------------------------------------------------------------------ */
    function boot() {
        var qs = J.env('QUERY_STRING') || '';
        var get = parse_str(qs);
        var post = {};
        var files = {};
        var ct = String(J.contentType() || '').toLowerCase();
        var method = String(J.env('REQUEST_METHOD') || 'GET').toUpperCase();

        /* PHP only fills $_POST for bodied methods */
        if (method !== 'POST' && method !== 'PUT') {
            ct = '';
        }
        if (ct.indexOf('application/x-www-form-urlencoded') === 0) {
            post = parse_str(J.rawBody());
        } else if (ct.indexOf('multipart/form-data') === 0) {
            var mp = J.multipart();
            (mp.fields || []).forEach(function (pair) { assignNested(post, pair[0], pair[1]); });
            (mp.files || []).forEach(function (pair) { assignNested(files, pair[0], pair[1]); });
        }

        /* $_SERVER mirrors the CGI environment plus a few derived entries */
        var server = J.envAll ? J.envAll() : {};
        server.REQUEST_METHOD = server.REQUEST_METHOD || 'GET';
        if (!server.SERVER_PORT) server.SERVER_PORT = '0';
        if (!server.REMOTE_ADDR) server.REMOTE_ADDR = '127.0.0.1';
        if (!server.PHP_SELF) server.PHP_SELF = server.SCRIPT_NAME || server.SCRIPT_FILENAME || '';
        if (!server.REQUEST_TIME) server.REQUEST_TIME = Math.floor(Date.now() / 1000);
        if (!server.HTTP_HOST && server.SERVER_NAME) server.HTTP_HOST = server.SERVER_NAME;
        if (!server.REQUEST_URI) {
            server.REQUEST_URI = (server.SCRIPT_NAME || '/') + (qs ? ('?' + qs) : '');
        }
        G.$_SERVER = server;

        G.$_GET = get;
        G.$_POST = post;
        G.$_FILES = files;
        G.$_COOKIE = G.$_COOKIE || {};
        Object.keys(G.$_COOKIE).forEach(function (k) {
            var v = G.$_COOKIE[k];
            if (typeof v === 'string') {
                try { G.$_COOKIE[k] = decodeURIComponent(v.replace(/\+/g, ' ')); } catch (e) { /* keep */ }
            }
        });
        G.$_SESSION = {};
        var req = {};
        Object.keys(get).forEach(function (k) { req[k] = get[k]; });
        Object.keys(post).forEach(function (k) { req[k] = post[k]; });
        Object.keys(G.$_COOKIE).forEach(function (k) { if (!(k in req)) req[k] = G.$_COOKIE[k]; });
        G.$_REQUEST = req;

        var auto = String(J.ini('jhp.session.auto_start') || '').toLowerCase();
        if (auto === '1' || auto === 'on' || auto === 'true' || auto === 'yes')
            session_start();
    }

    /* ------------------------------------------------------------------ */
    /* shutdown: flush buffers, persist sessions                          */
    /* ------------------------------------------------------------------ */
    var onceSeen = {};
    function include_once(path) {
        var k = String(path);
        if (onceSeen[k]) return true;
        onceSeen[k] = 1;
        return J.include(k);
    }
    function require_once(path) { return include_once(path); }
    J.includeOnce = include_once;

    var shutdownFns = [];
    function register_shutdown_function(fn) {
        if (typeof fn === 'function') shutdownFns.push(fn);
        return true;
    }
    function set_time_limit(sec) {
        return J.setTimeLimit ? J.setTimeLimit(Number(sec) || 0) : true;
    }
    function ignore_user_abort() { return 0; }
    function connection_aborted() { return 0; }
    function hrtime(prev) {
        var ns = (Date.now() % 1e9) * 1e6 + Math.floor(Math.random() * 1e6);
        var t = [Math.floor(Date.now() / 1000), ns];
        if (prev && prev[0] !== undefined) {
            var d = (t[0] - prev[0]) * 1e9 + (t[1] - prev[1]);
            if (d < 0) d = 0;
            return [Math.floor(d / 1e9), d % 1e9];
        }
        return t;
    }
    function shuffle(arr) {
        for (var i = arr.length - 1; i > 0; i--) {
            var j = Math.floor(Math.random() * (i + 1));
            var t = arr[i]; arr[i] = arr[j]; arr[j] = t;
        }
        return true;
    }
    function shutdown() {
        while (shutdownFns.length) {
            try { shutdownFns.shift()(); } catch (e) { }
        }
        while (bufStack.length) {
            var top = bufStack.pop();
            if (top.callback) out(String(top.callback(top.data, 2) || ''));
            else out(top.data);
        }
        if (sessData && sessId) {
            /* write + rename so concurrent workers never see a half file */
            try {
                var f = sessionFile(sessId);
                var tmp = f + '.' + J.pid() + '.tmp';
                J.writeFile(tmp, JSON.stringify(sessData));
                J.rename(tmp, f);
            } catch (e) { }
        }
        userFuncs = {};
        J.flush();
    }


    /* ------------------------------------------------------------------ */
    /* compatibility helpers                                              */
    /* ------------------------------------------------------------------ */
    function addslashes(v) {
        return String(v).replace(/[\\'"\u0000]/g, function (c) { return '\\' + c; });
    }
    function stripslashes(v) {
        return String(v).replace(/\\(.)/g, '$1');
    }
    /* strtr(s, from, to) is a per-character map; strtr(s, pairs) prefers the
       longest matching key at each position, like PHP */
    function strtr(s, a, b) {
        s = String(s);
        if (b !== undefined) {
            a = String(a); b = String(b);
            var out = '';
            for (var i = 0; i < s.length; i++) {
                var p = a.indexOf(s.charAt(i));
                out += (p >= 0 && p < b.length) ? b.charAt(p) : s.charAt(i);
            }
            return out;
        }
        var keys = Object.keys(a || {}).sort(function (x, y) { return y.length - x.length; });
        if (!keys.length) return s;
        var res = '';
        for (var j = 0; j < s.length; ) {
            var hit = null;
            for (var k = 0; k < keys.length; k++) {
                if (s.substr(j, keys[k].length) === keys[k]) { hit = keys[k]; break; }
            }
            if (hit !== null) { res += String(a[hit]); j += hit.length; }
            else { res += s.charAt(j); j++; }
        }
        return res;
    }
    function chunk_split(body, len, end) {
        body = String(body); len = Math.max(1, Number(len) || 76);
        end = end === undefined ? '\r\n' : String(end);
        var out = '';
        for (var i = 0; i < body.length; i += len)
            out += body.substr(i, len) + end;
        return out;
    }
    function strpbrk(s, chars) {
        s = String(s); chars = String(chars);
        for (var i = 0; i < s.length; i++)
            if (chars.indexOf(s.charAt(i)) >= 0) return s.substring(i);
        return false;
    }
    function valuesOf(x) {
        if (Array.isArray(x)) return x.slice();
        var o = x || {};
        return Object.keys(o).map(function (k) { return o[k]; });
    }
    function array_diff(a) {
        var rest = Array.prototype.slice.call(arguments, 1).map(function (x) { return valuesOf(x); });
        return valuesOf(a).filter(function (v) {
            for (var i = 0; i < rest.length; i++)
                for (var j = 0; j < rest[i].length; j++)
                    if (String(rest[i][j]) === String(v)) return false;
            return true;
        });
    }
    function array_intersect(a) {
        var rest = Array.prototype.slice.call(arguments, 1).map(function (x) { return valuesOf(x); });
        return valuesOf(a).filter(function (v) {
            for (var i = 0; i < rest.length; i++) {
                var found = false;
                for (var j = 0; j < rest[i].length; j++)
                    if (String(rest[i][j]) === String(v)) { found = true; break; }
                if (!found) return false;
            }
            return true;
        });
    }
    function array_merge_recursive() {
        var out = {};
        for (var i = 0; i < arguments.length; i++) {
            var src = arguments[i] || {};
            Object.keys(src).forEach(function (k) {
                if (out[k] === undefined) out[k] = src[k];
                else if (typeof out[k] === 'object' && typeof src[k] === 'object')
                    out[k] = array_merge_recursive(out[k], src[k]);
                else out[k] = [].concat(out[k], src[k]);
            });
        }
        return out;
    }
    function sort_by(arr, cmp, byKey) {
        var keys = Object.keys(arr);
        keys.sort(byKey ? function (x, y) { return cmp(String(x), String(y)); }
                        : function (x, y) { return cmp(arr[x], arr[y]); });
        var copy = {}, i;
        for (i = 0; i < keys.length; i++) copy[keys[i]] = arr[keys[i]];
        Object.keys(arr).forEach(function (k) { delete arr[k]; });
        for (i = 0; i < keys.length; i++) arr[keys[i]] = copy[keys[i]];
        return true;
    }
    function uasort(arr, cmp) { return sort_by(arr, cmp, false); }
    function uksort(arr, cmp) { return sort_by(arr, cmp, true); }

    /* serialize()/unserialize(): PHP's text format, so cached blobs written by
       PHP-era code still read back.  Objects are flattened to arrays. */
    function ser(v) {
        if (v === null || v === undefined) return 'N;';
        var t = typeof v;
        if (t === 'boolean') return 'b:' + (v ? 1 : 0) + ';';
        if (t === 'number') {
            if (v === Math.floor(v) && isFinite(v)) return 'i:' + v + ';';
            return 'd:' + String(v) + ';';
        }
        if (t === 'string') { var s = String(v); return 's:' + J.byteLength(s) + ':"' + s + '";'; }
        if (t === 'object') {
            var keys = Object.keys(v), out = 'a:' + keys.length + ':{';
            for (var i = 0; i < keys.length; i++) {
                var k = keys[i];
                out += (/^-?\d+$/.test(k) ? 'i:' + k : 's:' + J.byteLength(k) + ':"' + k + '"') + ';';
                out += ser(v[k]);
            }
            return out + '}';
        }
        return 'N;';
    }
    function serialize(v) { return ser(v); }
    function unserialize(str) {
        var s = String(str), i = 0;
        function byteLenAt(pos) {
            var c = s.charCodeAt(pos);
            if (c < 0x80) return 1;
            if (c < 0x800) return 2;
            if (c >= 0xd800 && c <= 0xdbff) return 4;
            return 3;
        }
        function rd() {
            var t = s.charAt(i);
            if (t === 'N') { i += 2; return null; }
            if (t === 'b') { i += 2; var bv = s.charAt(i) === '1'; i += 2; return bv; }
            if (t === 'i') {
                i += 2; var e = s.indexOf(';', i);
                var iv = parseInt(s.substring(i, e), 10); i = e + 1; return iv;
            }
            if (t === 'd') {
                i += 2; var e2 = s.indexOf(';', i);
                var dv = parseFloat(s.substring(i, e2)); i = e2 + 1; return dv;
            }
            if (t === 's') {
                i += 2; var c1 = s.indexOf(':', i);
                var len = parseInt(s.substring(i, c1), 10);
                i = c1 + 2;                     /* skip :" */
                var start = i, bytes = 0;
                while (i < s.length && bytes < len) {
                    bytes += byteLenAt(i);
                    i += (s.charCodeAt(i) >= 0xd800 && s.charCodeAt(i) <= 0xdbff) ? 2 : 1;
                }
                var sv = s.substring(start, i);
                i += 2;                         /* skip "; */
                return sv;
            }
            if (t === 'a' || t === 'O') {
                i += 2; var c2 = s.indexOf(':', i);
                var n = parseInt(s.substring(i, c2), 10);
                i = c2 + 2;                     /* skip :{ */
                var obj = [];
                for (var k = 0; k < n; k++) { var key = rd(); obj[key] = rd(); }
                i++;                            /* skip } */
                return obj;
            }
            throw new Error('unserialize(): malformed input at offset ' + i);
        }
        return rd();
    }

    /* ------------------------------------------------------------------ */
    /* export                                                             */
    /* ------------------------------------------------------------------ */
    var api = {
        echo: echo, print: print,
        var_dump: var_dump, print_r: print_r, var_export: var_export,
        printf: printf, sprintf: sprintf, vprintf: printf,
        ob_start: ob_start, ob_get_clean: ob_get_clean, ob_get_contents: ob_get_contents,
        ob_get_level: ob_get_level, ob_end_clean: ob_end_clean, ob_end_flush: ob_end_flush,
        ob_flush: ob_flush, flush: flush_,
        is_object: is_object, is_function: is_function, is_callable: is_callable,
        is_numeric: is_numeric, is_scalar: is_scalar, isset: isset, empty: empty_,
        gettype: gettype, intval: intval, floatval: floatval, doubleval: floatval,
        strval: strval, boolval: boolval, settype: settype,
        strlen: strlen, substr: substr, strpos: strpos, stripos: stripos, strrpos: strrpos,
        strstr: strstr, str_ireplace: str_ireplace, str_pad: str_pad, strtolower: strtolower,
        strtoupper: strtoupper, ucfirst: ucfirst, lcfirst: lcfirst, ucwords: ucwords,
        trim: trim, ltrim: ltrim, rtrim: rtrim, chop: rtrim,
        explode: explode, implode: implode, join: implode, strrev: strrev, str_split: str_split,
        substr_count: substr_count, nl2br: nl2br, htmlspecialchars: htmlspecialchars,
        htmlentities: htmlentities, html_entity_decode: html_entity_decode,
        strip_tags: strip_tags, bin2hex: bin2hex, hex2bin: hex2bin,
        number_format: number_format, wordwrap: wordwrap,
        count: count, sizeof: count, array_keys: array_keys, array_values: array_values,
        array_merge: array_merge, array_map: array_map, array_filter: array_filter,
        array_reduce: array_reduce, array_slice: array_slice,
        in_array: in_array, array_search: array_search, array_sum: array_sum,
        array_unique: array_unique, array_flip: array_flip, array_combine: array_combine,
        array_fill: array_fill, array_fill_keys: array_fill_keys, range: range,
        array_key_exists: array_key_exists, array_reverse: array_reverse,
        array_chunk: array_chunk, array_column: array_column, sort: sort, rsort: rsort,
        usort: usort, ksort: ksort, array_walk: array_walk,
        json_encode: json_encode, json_decode: json_decode,
        preg_match: preg_match, preg_match_all: preg_match_all, preg_replace: preg_replace,
        preg_split: preg_split, preg_quote: preg_quote,
        urlencode: urlencode, urldecode: urldecode, http_build_query: http_build_query,
        parse_url: parse_url, parse_str: parse_str,
        file_get_contents: file_get_contents, file_put_contents: file_put_contents,
        file_exists: file_exists, is_file: is_file, is_dir: is_dir, filesize: filesize,
        filemtime: filemtime, unlink: unlink, rename: rename, copy: copy, mkdir: mkdir,
        is_uploaded_file: is_uploaded_file, move_uploaded_file: move_uploaded_file,
        rmdir: rmdir, scandir: scandir, realpath: realpath, getcwd: getcwd, chdir: chdir,
        tempnam: tempnam, sys_get_temp_dir: sys_get_temp_dir, basename: basename,
        dirname: dirname, pathinfo: pathinfo, glob: glob, file: file, readfile: readfile,
        fopen: J.fopen, fread: J.fread, fwrite: J.fwrite, fclose: J.fclose,
        fseek: J.fseek, ftell: J.ftell, feof: J.feof, fflush: function () { return true; },
        fpassthru: fpassthru, rewind: rewind, fgets: fgets, fputs: fputs, fput: fputs,
        time: time, microtime: microtime, date: date, gmdate: gmdate, mktime: mktime,
        strtotime: strtotime, checkdate: checkdate,
        date_default_timezone_set: date_default_timezone_set,
        date_default_timezone_get: date_default_timezone_get,
        sleep: sleep, usleep: usleep,
        header: header, headers_sent: headers_sent, http_response_code: http_response_code,
        setcookie: setcookie, setrawcookie: setrawcookie, getallheaders: getallheaders,
        jhp_uname: jhp_uname,
        session_start: session_start,
        session_status: session_status, session_id: session_id,
        session_write_close: session_write_close, session_destroy: session_destroy,
        session_unset: session_unset, session_regenerate_id: session_regenerate_id,
        exit: exit_, die: die_,
        getenv: getenv, putenv: putenv,
        memory_get_usage: memory_get_usage, memory_get_peak_usage: memory_get_peak_usage,
        array_pad: array_pad, array_product: array_product, array_rand: array_rand,
        array_splice: array_splice, asort: asort, arsort: arsort, ksort: ksort,
        krsort: krsort, reset: reset, current: current, key: key, next: next,
        prev: prev, end: end, chr: chr, ord: ord, strcmp: strcmp, strncmp: strncmp,
        strcasecmp: strcasecmp, strncasecmp: strncasecmp, stristr: stristr,
        quotemeta: quotemeta, levenshtein: levenshtein, similar_text: similar_text,
        soundex: soundex, gmmktime: gmmktime, getmypid: getmypid, ini_get: ini_get,
        ini_set: ini_set, session_name: session_name, flock: flock,
        md5: md5_, sha1: sha1_, crc32: crc32_, hash: hash, hash_hmac: hash_hmac,
        md5_file: md5_file, sha1_file: sha1_file, hash_equals: hash_equals,
        bin2hex: bin2hex, hex2bin: hex2bin, jhpinfo: jhpinfo,
        array_is_list: array_is_list, array_key_first: array_key_first,
        array_key_last: array_key_last, vsprintf: vsprintf,
        json_last_error: json_last_error, json_last_error_msg: json_last_error_msg,
        serialize: serialize, unserialize: unserialize, addslashes: addslashes,
        stripslashes: stripslashes, strtr: strtr, chunk_split: chunk_split,
        strpbrk: strpbrk, array_diff: array_diff, array_intersect: array_intersect,
        array_merge_recursive: array_merge_recursive, uasort: uasort, uksort: uksort,
        preg_grep: preg_grep, header_remove: header_remove,
        base64_encode: base64_encode, base64_decode: base64_decode,
        random_int: random_int, random_bytes: random_bytes, uniqid: uniqid,
        password_hash: password_hash, password_verify: password_verify,
        error_log: error_log, trigger_error: trigger_error,
        function_exists: function_exists, extension_loaded: extension_loaded,
        get_loaded_extensions: get_loaded_extensions,
        array: array,
        round: round,
        max: max, min: min, rand: rand, mt_rand: mt_rand, mt_srand: mt_srand,
        decbin: decbin, bindec: bindec, dechex: dechex, hexdec: hexdec,
        decoct: decoct, octdec: octdec, base_convert: base_convert,
        str_word_count: str_word_count, gethostname: gethostname, php_uname: php_uname,
        define: define, defined: defined, constant: constant,
        register_shutdown_function: register_shutdown_function,
        set_time_limit: set_time_limit, ignore_user_abort: ignore_user_abort,
        connection_aborted: connection_aborted, hrtime: hrtime, shuffle: shuffle,
        include: include_, include_once: include_once_,
        require: require_, require_once: require_once_,
        log: log,
        deg2rad: deg2rad,
        rad2deg: rad2deg,
        intdiv: intdiv,
        fdiv: fdiv,
        mt_getrandmax: mt_getrandmax,
        strrchr: strrchr,
        strripos: strripos,
        strspn: strspn,
        strcspn: strcspn,
        substr_compare: substr_compare,
        substr_replace: substr_replace,
        addcslashes: addcslashes,
        stripcslashes: stripcslashes,
        strnatcmp: strnatcmp,
        strnatcasecmp: strnatcasecmp,
        count_chars: count_chars,
        str_getcsv: str_getcsv,
        array_count_values: array_count_values,
        array_diff_key: array_diff_key,
        array_diff_assoc: array_diff_assoc,
        array_intersect_key: array_intersect_key,
        array_intersect_assoc: array_intersect_assoc,
        array_replace: array_replace,
        array_replace_recursive: array_replace_recursive,
        array_walk_recursive: array_walk_recursive,
        array_multisort: array_multisort,
        is_iterable: is_iterable,
        is_countable: is_countable,
        get_debug_type: get_debug_type,
        class_exists: class_exists,
        method_exists: method_exists,
        property_exists: property_exists,
        get_class: get_class,
        get_parent_class: get_parent_class,
        get_object_vars: get_object_vars,
        get_class_methods: get_class_methods,
        is_a: is_a,
        is_subclass_of: is_subclass_of,
        spl_object_hash: spl_object_hash,
        spl_autoload_register: spl_autoload_register,
        spl_autoload_unregister: spl_autoload_unregister,
        spl_autoload_call: spl_autoload_call,
        call_user_func: call_user_func,
        call_user_func_array: call_user_func_array,
        preg_last_error: preg_last_error,
        preg_replace_callback: preg_replace_callback,
        hash_algos: hash_algos,
        hash_file: hash_file,
        hash_pbkdf2: hash_pbkdf2,
        password_get_info: password_get_info,
        password_needs_rehash: password_needs_rehash,
        idate: idate,
        getdate: getdate,
        cal_days_in_month: cal_days_in_month,
        fgetc: fgetc,
        fgetcsv: fgetcsv,
        fputcsv: fputcsv,
        tmpfile: tmpfile,
        is_readable: is_readable,
        is_writable: is_writable,
        is_executable: is_executable,
        stat: stat,
        lstat: lstat,
        fstat: fstat,
        fileperms: fileperms,
        filetype: filetype,
        filectime: filectime,
        fileatime: fileatime,
        touch: touch,
        chmod: chmod,
        disk_free_space: disk_free_space,
        symlink: symlink,
        link: link,
        readlink: readlink,
        clearstatcache: clearstatcache,
        fnmatch: fnmatch,
        parse_ini_file: parse_ini_file,
        opendir: opendir,
        readdir: readdir,
        rewinddir: rewinddir,
        closedir: closedir,
        dir: dir,
        escapeshellarg: escapeshellarg,
        escapeshellcmd: escapeshellcmd,
        shell_exec: shell_exec,
        exec: exec,
        system: system,
        passthru: passthru,
        error_reporting: error_reporting,
        set_error_handler: set_error_handler,
        restore_error_handler: restore_error_handler,
        error_get_last: error_get_last,
        error_clear_last: error_clear_last,
        php_sapi_name: php_sapi_name,
        php_host_info: php_host_info,
        php_host_start: php_host_start,
        php_ext_load: php_ext_load,
        php_ext_info: php_ext_info,
        php_ext_unload: php_ext_unload,
        php_ext_call: php_ext_call,
        php_ext_call_bytes: php_ext_call_bytes,
        php_eval: php_eval,
        phpversion: phpversion,
        version_compare: version_compare,
        connection_status: connection_status,
        headers_list: headers_list,
        phpinfo: phpinfo,
        ctype_digit: ctype_digit,
        ctype_alpha: ctype_alpha,
        ctype_alnum: ctype_alnum,
        ctype_space: ctype_space,
        ctype_upper: ctype_upper,
        ctype_lower: ctype_lower,
        ctype_punct: ctype_punct,
        ctype_xdigit: ctype_xdigit,
        sys_getloadavg: sys_getloadavg, chown: chown,
        crypt: crypt, sha512: sha512,
        gzcompress: gzcompress, gzuncompress: gzuncompress, gzencode: gzencode, gzdecode: gzdecode,
        gethostbyname: gethostbyname, gethostbyaddr: gethostbyaddr, checkdnsrr: checkdnsrr,
        fsockopen: fsockopen, pfsockopen: pfsockopen, stream_get_contents: stream_get_contents,
        get_headers: get_headers, proc_open: proc_open, proc_close: proc_close,
        get_defined_vars: get_defined_vars, compact: compact, extract: extract,
        interface_exists: interface_exists, jhp_declare_interface: jhp_declare_interface,
        metaphone: metaphone,
        __jhp_args: __jhp_args, __jhp_nargs: __jhp_nargs, __jhp_arg: __jhp_arg,
        __jhp_key: __jhp_key,
        __jhp_publish: __jhp_publish,
        func_get_args: func_get_args, func_num_args: func_num_args, func_get_arg: func_get_arg,
        __jhp_compact: __jhp_compact,
        zlib_encode: zlib_encode, zlib_decode: zlib_decode, gzinflate: gzinflate, gzdeflate: gzdeflate,
        filter_var: filter_var,
        filter_input: filter_input,
        filter_has_var: filter_has_var,
        filter_list: filter_list
    };

    Object.keys(api).forEach(function (k) { G[k] = api[k]; });

    G.JHP_EOL = '\n';
    G.PHP_EOL = '\n';
    G.PHP_INT_MAX = 9007199254740991;
    G.JHP_OS = (J.uname().sysname || '').toLowerCase() === 'windows' ? 'WINNT' : 'Linux';
    G.JHP_INT_MAX = 9007199254740991;
    G.JHP_DEBUG = 0;
    G.JHP_OS_FAMILY = G.JHP_OS === 'WINNT' ? 'Windows' : 'Linux';

    /* common PHP constants, so straight ports of PHP code keep working */
    G.FILE_USE_INCLUDE_PATH = 1; G.FILE_IGNORE_NEW_LINES = 2;
    G.FILE_SKIP_EMPTY_LINES = 4; G.FILE_APPEND = 8;
    G.LOCK_SH = 1; G.LOCK_EX = 2; G.LOCK_UN = 3;
    G.SORT_REGULAR = 0; G.SORT_NUMERIC = 1; G.SORT_STRING = 2;
    G.SORT_DESC = 3; G.SORT_ASC = 4; G.SORT_FLAG_CASE = 8;
    G.COUNT_NORMAL = 0; G.COUNT_RECURSIVE = 1;
    G.ENT_NOQUOTES = 0; G.ENT_COMPAT = 2; G.ENT_QUOTES = 3; G.ENT_SUBSTITUTE = 8;
    G.JSON_PRETTY_PRINT = 128; G.JSON_UNESCAPED_SLASHES = 64;
    G.JSON_UNESCAPED_UNICODE = 256; G.JSON_THROW_ON_ERROR = 4194304;
    G.PATH_SEPARATOR = G.JHP_OS === 'WINNT' ? ';' : ':';
    G.DIRECTORY_SEPARATOR = G.JHP_OS === 'WINNT' ? '\\' : '/';
    G.PHP_OS = G.JHP_OS;
    G.PHP_OS_FAMILY = G.JHP_OS_FAMILY;
    G.PHP_INT_SIZE = 8; G.PHP_FLOAT_EPSILON = Number.EPSILON;
    G.PHP_FLOAT_MAX = Number.MAX_VALUE; G.PHP_FLOAT_MIN = 5e-324; G.PHP_FLOAT_DIG = 15;
    G.M_PI = Math.PI; G.M_E = Math.E; G.M_SQRT2 = Math.SQRT2;
    G.M_LN2 = Math.LN2; G.M_LN10 = Math.LN10;
    G.M_LOG2E = Math.LOG2E; G.M_LOG10E = Math.LOG10E;
    G.M_PI_2 = Math.PI / 2; G.M_PI_4 = Math.PI / 4;
    G.M_1_PI = 1 / Math.PI; G.M_2_PI = 2 / Math.PI; G.M_SQRT1_2 = Math.SQRT1_2;
    G.E_ALL = 32767; G.E_ERROR = 1; G.E_WARNING = 2; G.E_PARSE = 4;
    G.E_NOTICE = 8; G.E_STRICT = 2048; G.E_DEPRECATED = 8192;
    G.PREG_PATTERN_ORDER = 1; G.PREG_SET_ORDER = 2;
    G.PREG_OFFSET_CAPTURE = 256; G.PREG_SPLIT_NO_EMPTY = 1;
    G.PREG_SPLIT_DELIM_CAPTURE = 2;
    G.STR_PAD_LEFT = 0; G.STR_PAD_RIGHT = 1; G.STR_PAD_BOTH = 2;
    G.ARRAY_FILTER_USE_BOTH = 1; G.ARRAY_FILTER_USE_KEY = 2;
    G.CASE_LOWER = 0; G.CASE_UPPER = 1;

    /* the small constant set PHP scripts reach for most often */
    var constants = {
        STR_PAD_LEFT: 0, STR_PAD_RIGHT: 1, STR_PAD_BOTH: 2,
        SORT_REGULAR: 0, SORT_NUMERIC: 1, SORT_STRING: 2,
        COUNT_NORMAL: 0, COUNT_RECURSIVE: 1,
        ENT_QUOTES: 3, ENT_COMPAT: 2, ENT_NOQUOTES: 0,
        JSON_HEX_TAG: 1, JSON_HEX_AMP: 2, JSON_HEX_APOS: 4, JSON_HEX_QUOT: 8,
        JSON_PRETTY_PRINT: 128, JSON_UNESCAPED_SLASHES: 64, JSON_UNESCAPED_UNICODE: 256,
        FILE_APPEND: 8, LOCK_EX: 2, LOCK_SH: 1, LOCK_UN: 3,
        SEEK_SET: 0, SEEK_CUR: 1, SEEK_END: 2,
        PATHINFO_DIRNAME: 1, PATHINFO_BASENAME: 2, PATHINFO_EXTENSION: 4,
        PATHINFO_FILENAME: 8,
        M_PI: Math.PI, M_E: Math.E, M_SQRT2: Math.SQRT2,
        NAN: NaN, INF: Infinity,
        /* error levels PHP scripts pass to trigger_error()/error_reporting() */
        E_USER_ERROR: 256, E_USER_WARNING: 512, E_USER_NOTICE: 1024,
        E_USER_DEPRECATED: 16384,
        /* filter extension */
        FILTER_DEFAULT: 516, FILTER_UNSAFE_RAW: 516,
        FILTER_VALIDATE_INT: 257, FILTER_VALIDATE_BOOLEAN: 258,
        FILTER_VALIDATE_FLOAT: 259, FILTER_VALIDATE_REGEXP: 272,
        FILTER_VALIDATE_URL: 273, FILTER_VALIDATE_EMAIL: 274,
        FILTER_VALIDATE_IP: 275,
        FILTER_SANITIZE_STRING: 513, FILTER_SANITIZE_SPECIAL_CHARS: 515,
        FILTER_SANITIZE_EMAIL: 517, FILTER_SANITIZE_URL: 518,
        FILTER_SANITIZE_NUMBER_INT: 519, FILTER_SANITIZE_NUMBER_FLOAT: 520,
        FILTER_SANITIZE_FULL_SPECIAL_CHARS: 522,
        MB_CASE_UPPER: 0, MB_CASE_LOWER: 1, MB_CASE_TITLE: 2, MB_CASE_FOLD: 3,
        CAL_GREGORIAN: 0, CAL_JULIAN: 1, CAL_JEWISH: 2, CAL_FRENCH: 3,
        PHP_ROUND_HALF_UP: 1, PHP_ROUND_HALF_DOWN: 2,
        PHP_ROUND_HALF_EVEN: 3, PHP_ROUND_HALF_ODD: 4,
        FILTER_NULL_ON_FAILURE: 134217728,
        FILTER_FLAG_ALLOW_FRACTION: 4096, FILTER_FLAG_ALLOW_THOUSAND: 8192,
        FILTER_FLAG_ALLOW_SCIENTIFIC: 16384,
        INPUT_POST: 2, INPUT_GET: 1, INPUT_COOKIE: 4, INPUT_SERVER: 5,
        INPUT_ENV: 0,
        /* the pseudo-algorithm password_hash() uses here */
        PASSWORD_DEFAULT: 1, PASSWORD_JHP: 1,
        CONNECTION_NORMAL: 0, CONNECTION_ABORTED: 1, CONNECTION_TIMEOUT: 2,
        PHP_SESSION_DISABLED: 0, PHP_SESSION_NONE: 1, PHP_SESSION_ACTIVE: 2,
        /* ctype / fnmatch */
        FNM_NOESCAPE: 2, FNM_PATHNAME: 1, FNM_PERIOD: 4, FNM_CASEFOLD: 16
    };
    Object.keys(constants).forEach(function (k) { G[k] = constants[k]; });

    /* var_dump / print_r are defined separately because they close over out() */
    function var_dump() {
        for (var i = 0; i < arguments.length; i++)
            out(dumpValue(arguments[i], 0) + '\n');
    }
    function dumpValue(v, depth) {
        var pad = '  '.repeat(depth);
        if (v === null || v === undefined) return pad + 'NULL';
        if (typeof v === 'boolean') return pad + 'bool(' + (v ? 'true' : 'false') + ')';
        if (typeof v === 'number') return pad + (Number.isInteger(v) ? 'int(' + v + ')' : 'float(' + v + ')');
        if (typeof v === 'string') return pad + 'string(' + v.length + ') "' + v + '"';
        if (Array.isArray(v)) {
            var s = pad + 'array(' + v.length + ') {\n';
            v.forEach(function (item, i) {
                s += pad + '  [' + i + ']=>\n' + dumpValue(item, depth + 1) + '\n';
            });
            return s + pad + '}';
        }
        if (typeof v === 'function') return pad + 'object(Closure)';
        var o = pad + 'object(' + (v.constructor ? v.constructor.name : 'Object') + ') {\n';
        Object.keys(v).forEach(function (k) {
            o += pad + '  ["' + k + '"]=>\n' + dumpValue(v[k], depth + 1) + '\n';
        });
        return o + pad + '}';
    }
    function print_r(v) {
        var r = printValue(v, 0);
        if (arguments.length > 1 && arguments[1] === true) return r;
        out(r + '\n');
        return true;
    }
    function printValue(v, depth) {
        var pad = '    '.repeat(depth);
        if (v === null || v === undefined) return pad;
        if (typeof v !== 'object') return pad + String(v);
        var s = 'Array\n' + pad + '(\n';
        Object.keys(v).forEach(function (k) {
            var item = v[k];
            if (item !== null && typeof item === 'object') s += pad + '    [' + k + '] => ' + printValue(item, depth + 1) + '\n';
            else s += pad + '    [' + k + '] => ' + String(item) + '\n';
        });
        return s + pad + ')';
    }
    function var_export(v, ret) {
        var s = exportValue(v, 0);
        if (ret) return s;
        out(s);
        return null;
    }
    function exportValue(v, depth) {
        var pad = '  '.repeat(depth);
        if (v === null || v === undefined) return 'NULL';
        if (typeof v === 'boolean') return v ? 'true' : 'false';
        if (typeof v === 'number') return String(v);
        if (typeof v === 'string') return "'" + v.replace(/\\/g, '\\\\').replace(/'/g, "\\'") + "'";
        if (Array.isArray(v)) {
            var s = 'array (\n';
            v.forEach(function (item, i) {
                s += pad + '  ' + i + ' => ' + exportValue(item, depth + 1) + ',\n';
            });
            return s + pad + ')';
        }
        var o = 'array (\n';
        Object.keys(v).forEach(function (k) {
            o += pad + "  '" + k + "' => " + exportValue(v[k], depth + 1) + ',\n';
        });
        return o + pad + ')';
    }



    /* ---- maths: PHP exposes these as plain functions, JS only on Math ---- */
    /* mode: 1 HALF_UP (default), 2 HALF_DOWN, 3 HALF_EVEN, 4 HALF_ODD */
    function round(v, precision, mode) {
        var m = Math.pow(10, precision || 0);
        var x = Number(v) * m;
        if (!isFinite(x)) return Number(v);
        var sign = x < 0 ? -1 : 1, a = Math.abs(x);
        var whole = Math.floor(a), frac = a - whole, r;
        if (frac > 0.5) r = whole + 1;
        else if (frac < 0.5) r = whole;
        else if (mode === 2) r = whole;                       /* HALF_DOWN */
        else if (mode === 3) r = (whole % 2 === 0) ? whole : whole + 1;   /* HALF_EVEN */
        else if (mode === 4) r = (whole % 2 === 1) ? whole : whole + 1;   /* HALF_ODD */
        else r = whole + 1;                                   /* HALF_UP */
        return sign * r / m;
    }
    function _minmax(args, sign) {
        var list;
        if (args.length === 1 && args[0] !== null && typeof args[0] === 'object')
            list = Object.keys(args[0]).map(function (k) { return args[0][k]; });
        else
            list = Array.prototype.slice.call(args);
        if (!list.length)
            return null;
        var best = list[0];
        for (var i = 1; i < list.length; i++) {
            if ((Number(list[i]) - Number(best)) * sign > 0)
                best = list[i];
        }
        return best;
    }
    function max() { return _minmax(arguments, 1); }
    function min() { return _minmax(arguments, -1); }
    function rand(a, b) {
        if (a === undefined) return Math.floor(Math.random() * 2147483648);
        if (b === undefined) { b = a; a = 0; }
        a = Math.floor(Number(a)); b = Math.floor(Number(b));
        return a + Math.floor(Math.random() * (b - a + 1));
    }
    function mt_rand(a, b) { return rand(a, b); }
    function mt_srand() { return null; }
    function decbin(n) { return (Number(n) >>> 0).toString(2); }
    function bindec(s) { return parseInt(String(s), 2); }
    function dechex(n) { return (Number(n) >>> 0).toString(16); }
    function hexdec(s) { return parseInt(String(s), 16); }
    function decoct(n) { return (Number(n) >>> 0).toString(8); }
    function octdec(s) { return parseInt(String(s), 8); }
    function base_convert(s, from, to) { return parseInt(String(s), from).toString(to); }
    function str_word_count(str) {
        var m = String(str).match(/[A-Za-z\u00C0-\u024F']+/g);
        return m ? m.length : 0;
    }
    function gethostname() { return J.uname().nodename || ''; }
    function php_uname(mode) {
        var u = J.uname();
        switch (mode) {
        case 's': return u.sysname;
        case 'n': return u.nodename;
        case 'r': return u.release;
        case 'v': return u.version;
        case 'm': return u.machine;
        default: return u.sysname + ' ' + u.nodename + ' ' + u.release + ' ' + u.version + ' ' + u.machine;
        }
    }

    /* ================================================================== */
    /* PHP manual parity: the core families that were still missing       */
    /* ================================================================== */

    /* ---- math ------------------------------------------------------- */
    function log(x, base) {
        x = Number(x);
        return base === undefined ? Math.log(x) : Math.log(x) / Math.log(Number(base));
    }
    function deg2rad(d) { return Number(d) * Math.PI / 180; }
    function rad2deg(r) { return Number(r) * 180 / Math.PI; }
    function intdiv(a, b) {
        a = Math.trunc(Number(a)); b = Math.trunc(Number(b));
        if (b === 0)
            throw new Error('Division by zero');
        return Math.trunc(a / b);
    }
    function fdiv(a, b) {
        a = Number(a); b = Number(b);
        if (b === 0) {
            if (a === 0 || isNaN(a)) return NaN;
            return a > 0 ? Infinity : -Infinity;
        }
        return a / b;
    }
    function mt_getrandmax() { return 2147483647; }

    /* ---- strings ---------------------------------------------------- */
    function strrchr(h, needle) {
        h = String(h);
        needle = String(needle).charAt(0);
        var i = h.lastIndexOf(needle);
        return i < 0 ? false : h.substring(i);
    }
    function strripos(h, needle, offset) {
        h = String(h).toLowerCase();
        needle = String(needle).toLowerCase();
        var start = h.length;
        if (offset !== undefined && offset !== null) {
            offset = Number(offset);
            start = offset < 0 ? Math.max(0, h.length + offset) : Math.min(h.length, offset);
        }
        var i = h.lastIndexOf(needle, start);
        return i < 0 ? false : i;
    }
    function strspn(s, mask, start, len) {
        s = String(s); mask = String(mask);
        start = start ? Number(start) : 0;
        if (start < 0) start = Math.max(0, s.length + start);
        var end = len === undefined ? s.length : Math.min(s.length, start + Number(len));
        var n = 0;
        for (var i = start; i < end; i++) {
            if (mask.indexOf(s.charAt(i)) < 0) break;
            n++;
        }
        return n;
    }
    function strcspn(s, mask, start, len) {
        s = String(s); mask = String(mask);
        start = start ? Number(start) : 0;
        if (start < 0) start = Math.max(0, s.length + start);
        var end = len === undefined ? s.length : Math.min(s.length, start + Number(len));
        var n = 0;
        for (var i = start; i < end; i++) {
            if (mask.indexOf(s.charAt(i)) >= 0) break;
            n++;
        }
        return n;
    }
    function substr_compare(a, b, offset, len, ci) {
        a = String(a); b = String(b);
        offset = Number(offset) || 0;
        if (offset < 0) offset = Math.max(0, a.length + offset);
        var x = len === undefined ? a.substring(offset) : a.substr(offset, Number(len));
        var y = b;
        if (ci) { x = x.toLowerCase(); y = y.toLowerCase(); }
        return x === y ? 0 : (x < y ? -1 : 1);
    }
    function substr_replace(s, repl, start, len) {
        s = String(s);
        start = Number(start) || 0;
        if (start < 0) start = Math.max(0, s.length + start);
        var end;
        if (len === undefined) end = s.length;
        else { len = Number(len); end = len < 0 ? s.length + len : start + len; }
        if (end < start) end = start;
        return s.substring(0, start) + String(repl === null || repl === undefined ? '' : repl) + s.substring(end);
    }
    function addcslashes(s, chars) {
        var set = String(chars), esc = { '\n': '\\n', '\t': '\\t', '\r': '\\r', '\v': '\\v',
                                         '\b': '\\b', '\f': '\\f', '\\': '\\\\' };
        var r = '';
        function wanted(c) {
            if (set.indexOf(c) >= 0) return true;
            for (var j = 0; j + 3 < set.length + 1; j++)
                if (set.charAt(j + 1) === '.' && set.charAt(j + 2) === '.' &&
                    c >= set.charAt(j) && c <= set.charAt(j + 3)) return true;
            return false;
        }
        for (var i = 0; i < String(s).length; i++) {
            var c = String(s).charAt(i);
            if (wanted(c)) {
                if (esc[c]) r += esc[c];
                else if (c >= ' ' && c <= '~') r += '\\' + c;
                else r += '\\' + ('00' + (c.charCodeAt(0) & 0xff).toString(8)).slice(-3);
            } else {
                r += c;
            }
        }
        return r;
    }
    function stripcslashes(s) {
        return String(s).replace(/\\(x[0-9a-fA-F]{1,2}|[0-7]{1,3}|.)/g, function (m, e) {
            if (e.charAt(0) === 'x') return String.fromCharCode(parseInt(e.substring(1), 16));
            if (/^[0-7]+$/.test(e)) return String.fromCharCode(parseInt(e, 8));
            var map = { n: '\n', t: '\t', r: '\r', v: '\v', b: '\b', f: '\f', '\\': '\\', a: '\x07' };
            return map[e] !== undefined ? map[e] : e;
        });
    }
    /* natural order: "img12" sorts after "img2" */
    function _natChunks(s) {
        return String(s).match(/(\d+|\D+)/g) || [];
    }
    function _natcmp(a, b, ci) {
        var x = _natChunks(a), y = _natChunks(b), i;
        if (ci) { x = x.map(function (t) { return t.toLowerCase(); }); y = y.map(function (t) { return t.toLowerCase(); }); }
        for (i = 0; i < x.length && i < y.length; i++) {
            var p = x[i], q = y[i];
            if (/^\d/.test(p) && /^\d/.test(q)) {
                var pn = parseInt(p, 10), qn = parseInt(q, 10);
                if (pn !== qn) return pn < qn ? -1 : 1;
                if (p.length !== q.length) return p.length < q.length ? -1 : 1;
            } else if (p !== q) {
                return p < q ? -1 : 1;
            }
        }
        if (x.length === y.length) return 0;
        return x.length < y.length ? -1 : 1;
    }
    function strnatcmp(a, b) { return _natcmp(a, b, false); }
    function strnatcasecmp(a, b) { return _natcmp(a, b, true); }
    function count_chars(s, mode) {
        s = String(s);
        var bins = {}, i, k, r = [];
        for (i = 0; i < 256; i++) bins[i] = 0;
        for (i = 0; i < s.length; i++) bins[s.charCodeAt(i) & 0xff]++;
        mode = mode === undefined ? 0 : Number(mode);
        if (mode === 0 || mode === 1 || mode === 2) {
            var o = {};
            for (i = 0; i < 256; i++) {
                if (mode === 0) o[i] = bins[i];
                else if (mode === 1) { if (bins[i] > 0) o[i] = bins[i]; }
                else if (bins[i] === 0) o[i] = 0;
            }
            return o;
        }
        if (mode === 3) {
            for (i = 0; i < 256; i++) if (bins[i] > 0) r.push(String.fromCharCode(i));
            return r.join('');
        }
        for (i = 0; i < 256; i++) if (bins[i] === 0) r.push(String.fromCharCode(i));
        return r.join('');
    }
    function str_getcsv(line, sep, quote, esc) {
        sep = sep === undefined || sep === '' ? ',' : String(sep).charAt(0);
        quote = quote === undefined || quote === '' ? '"' : String(quote).charAt(0);
        esc = esc === undefined ? '\\' : String(esc).charAt(0);
        var s = String(line), fields = [], cur = '', inQ = false, i = 0;
        while (i < s.length) {
            var c = s.charAt(i);
            if (inQ) {
                if (c === esc && s.charAt(i + 1) === quote) { cur += quote; i += 2; continue; }
                if (c === quote) {
                    if (s.charAt(i + 1) === quote) { cur += quote; i += 2; continue; }
                    inQ = false; i++; continue;
                }
                cur += c; i++; continue;
            }
            if (c === quote) { inQ = true; i++; continue; }
            if (c === sep) { fields.push(cur); cur = ''; i++; continue; }
            cur += c; i++;
        }
        fields.push(cur);
        return fields;
    }

    /* ---- arrays ----------------------------------------------------- */
    function array_count_values(a) {
        var o = {};
        valuesOf(a || {}).forEach(function (v) {
            var k = String(v);
            o[k] = (o[k] || 0) + 1;
        });
        return o;
    }
    function array_diff_key(a) {
        var rest = Array.prototype.slice.call(arguments, 1).map(function (x) { return Object.keys(x || {}); });
        var o = {};
        Object.keys(a || {}).forEach(function (k) {
            for (var i = 0; i < rest.length; i++)
                if (rest[i].indexOf(k) >= 0) return;
            o[k] = a[k];
        });
        return o;
    }
    function array_diff_assoc(a) {
        var rest = Array.prototype.slice.call(arguments, 1);
        var o = {};
        Object.keys(a || {}).forEach(function (k) {
            for (var i = 0; i < rest.length; i++) {
                var b = rest[i] || {};
                if (Object.prototype.hasOwnProperty.call(b, k) && String(b[k]) === String(a[k])) return;
            }
            o[k] = a[k];
        });
        return o;
    }
    function array_intersect_key(a) {
        var rest = Array.prototype.slice.call(arguments, 1).map(function (x) { return Object.keys(x || {}); });
        var o = {};
        Object.keys(a || {}).forEach(function (k) {
            for (var i = 0; i < rest.length; i++)
                if (rest[i].indexOf(k) < 0) return;
            o[k] = a[k];
        });
        return o;
    }
    function array_intersect_assoc(a) {
        var rest = Array.prototype.slice.call(arguments, 1);
        var o = {};
        Object.keys(a || {}).forEach(function (k) {
            for (var i = 0; i < rest.length; i++) {
                var b = rest[i] || {};
                if (!Object.prototype.hasOwnProperty.call(b, k) || String(b[k]) !== String(a[k])) return;
            }
            o[k] = a[k];
        });
        return o;
    }
    function array_replace(a) {
        var o = {}, i, k;
        for (i = 0; i < arguments.length; i++) {
            var src = arguments[i] || {};
            for (k in src)
                if (Object.prototype.hasOwnProperty.call(src, k)) o[k] = src[k];
        }
        return o;
    }
    function array_replace_recursive(a) {
        var o = {}, i, k;
        for (i = 0; i < arguments.length; i++) {
            var src = arguments[i] || {};
            for (k in src) {
                if (!Object.prototype.hasOwnProperty.call(src, k)) continue;
                if (o[k] !== null && typeof o[k] === 'object' && src[k] !== null && typeof src[k] === 'object')
                    o[k] = array_replace_recursive(o[k], src[k]);
                else
                    o[k] = src[k];
            }
        }
        return o;
    }
    function array_walk_recursive(arr, cb, userdata) {
        function walk(node) {
            Object.keys(node || {}).forEach(function (k) {
                var v = node[k];
                if (v !== null && typeof v === 'object') walk(v);
                else cb(v, k, userdata);
            });
        }
        walk(arr);
        return true;
    }
    /* array_multisort($a, SORT_DESC, $b, ...) - column sorts stay aligned */
    function array_multisort() {
        var cols = [], dirs = [], types = [], cur = -1, i;
        for (i = 0; i < arguments.length; i++) {
            var a = arguments[i];
            if (typeof a === 'number') {
                if (cur < 0) continue;
                if (a === 3 || a === 4) dirs[cur] = (a === 3) ? -1 : 1;
                else types[cur] = a;
            } else {
                cols.push(a);
                dirs.push(1);
                types.push(0);
                cur++;
            }
        }
        if (cols.length === 0) return false;
        if (cols.length === 1) return true;
        var base = cols[0];
        var keys = Object.keys(base);
        function colval(c, k) {
            var v = cols[c][k];
            if (types[c] === 1) return Number(v) || 0;
            if (types[c] === 2) return String(v === null || v === undefined ? '' : v);
            return v;
        }
        keys.sort(function (x, y) {
            for (var c = 0; c < cols.length; c++) {
                var av = colval(c, x), bv = colval(c, y), r;
                if (types[c] === 1) r = av - bv;
                else if (typeof av === 'number' && typeof bv === 'number') r = av - bv;
                else {
                    av = String(av === null || av === undefined ? '' : av);
                    bv = String(bv === null || bv === undefined ? '' : bv);
                    r = av === bv ? 0 : (av < bv ? -1 : 1);
                }
                if (r) return r * dirs[c];
            }
            return 0;
        });
        cols.forEach(function (col) {
            var vals = keys.map(function (k) { return col[k]; });
            var list = Array.isArray(col);
            Object.keys(col).forEach(function (k) { delete col[k]; });
            vals.forEach(function (v, idx) { col[list ? idx : keys[idx]] = v; });
        });
        return true;
    }

    /* ---- variable handling ------------------------------------------ */
    function is_iterable(v) {
        return Array.isArray(v) || (v !== null && typeof v === 'object');
    }
    function is_countable(v) { return is_iterable(v); }
    function get_debug_type(v) {
        if (v === null || v === undefined) return 'null';
        if (typeof v === 'boolean') return 'bool';
        if (typeof v === 'number') return Number.isInteger(v) ? 'int' : 'float';
        if (typeof v === 'string') return 'string';
        if (Array.isArray(v)) return 'array';
        if (typeof v === 'function') return 'Closure';
        if (typeof v === 'object' && v.constructor && v.constructor.name) return v.constructor.name;
        return 'object';
    }

    /* ---- classes / objects ------------------------------------------ */
    function _classOf(x) {
        if (typeof x === 'string') return G[x];
        if (typeof x === 'function') return x;
        if (x && x.constructor) return x.constructor;
        return null;
    }
    function class_exists(name) { return typeof G[String(name)] === 'function'; }
    function _protoHas(proto, name, wantFn) {
        var p = proto;
        while (p && p !== Object.prototype) {
            if (Object.prototype.hasOwnProperty.call(p, name)) {
                if (!wantFn) return true;
                if (typeof p[name] === 'function') return true;
            }
            p = Object.getPrototypeOf(p);
        }
        return false;
    }
    function method_exists(obj, name) {
        name = String(name);
        if (obj !== null && typeof obj === 'object') {
            if (typeof obj[name] === 'function') return true;
            if (obj.constructor && _protoHas(obj.constructor.prototype, name, true)) return true;
        }
        var c = _classOf(obj);
        return !!(typeof c === 'function' && c.prototype && _protoHas(c.prototype, name, true));
    }
    function property_exists(obj, name) {
        name = String(name);
        if (typeof obj === 'string' || typeof obj === 'function') {
            var c = _classOf(obj);
            return !!(c && c.prototype && _protoHas(c.prototype, name, false));
        }
        return obj !== null && obj !== undefined && name in Object(obj);
    }
    function get_class(obj) {
        if (obj === null || obj === undefined) return false;
        if (obj.constructor && obj.constructor.name) return obj.constructor.name;
        return 'Object';
    }
    function get_parent_class(obj) {
        var c = _classOf(obj);
        if (!c) return false;
        var p = Object.getPrototypeOf(c.prototype || {});
        if (!p || p === Object.prototype || !p.constructor) return false;
        return p.constructor.name || false;
    }
    function get_object_vars(obj) {
        var o = {};
        if (!obj) return o;
        Object.keys(obj).forEach(function (k) { o[k] = obj[k]; });
        return o;
    }
    function get_class_methods(c) {
        c = _classOf(c);
        if (!c || !c.prototype) return [];
        var out2 = [], p = c.prototype;
        while (p && p !== Object.prototype) {
            Object.getOwnPropertyNames(p).forEach(function (k) {
                if (k !== 'constructor' && typeof p[k] === 'function' && out2.indexOf(k) < 0) out2.push(k);
            });
            p = Object.getPrototypeOf(p);
        }
        return out2;
    }
    function is_a(obj, cls, allowString) {
        var want = String(cls);
        if (typeof obj === 'string') {
            if (!allowString) return false;
            if (want.toLowerCase() === obj.toLowerCase()) return true;
            obj = G[obj];
        }
        var c = _classOf(obj);
        while (c && c.prototype) {
            if ((c.name || '') === want) return true;
            var p = Object.getPrototypeOf(c.prototype);
            c = (p && p.constructor && p.constructor !== Object) ? p.constructor : null;
        }
        return false;
    }
    function is_subclass_of(obj, cls, allowString) {
        var c = _classOf(obj);
        if (!c || !c.prototype) return false;
        var p = Object.getPrototypeOf(c.prototype);
        c = p && p.constructor ? p.constructor : null;
        var want = String(cls);
        while (c && c.prototype) {
            if ((c.name || '') === want) return true;
            var q = Object.getPrototypeOf(c.prototype);
            c = (q && q.constructor && q.constructor !== Object) ? q.constructor : null;
        }
        return false;
    }
    var _objIds = null, _objIdNext = 1;
    function spl_object_hash(obj) {
        if (obj === null || typeof obj !== 'object') return '';
        if (!_objIds) _objIds = new WeakMap();
        if (!_objIds.has(obj)) _objIds.set(obj, String(_objIdNext++).padStart(16, '0'));
        return _objIds.get(obj);
    }
    var _autoloaders = [];
    function spl_autoload_register(cb) { _autoloaders.push(cb); return true; }
    function spl_autoload_unregister(cb) {
        var i = _autoloaders.indexOf(cb);
        if (i < 0) return false;
        _autoloaders.splice(i, 1);
        return true;
    }
    function spl_autoload_call(name) {
        for (var i = 0; i < _autoloaders.length; i++) _autoloaders[i](String(name));
        return null;
    }

    /* ---- function handling ------------------------------------------ */
    /* A compiled template runs inside an IIFE, so its top-level `function f(){}`
       declarations are not properties of the global object.  The compiler
       publishes them here right after the definition, which is what every
       name-based callback in PHP needs (call_user_func, array_map('f'),
       function_exists, is_callable). */
    var userFuncs = {};
    /* PHP array keys that look like integers are integers; "01" stays a string */
    function __jhp_key(k) {
        var s = String(k);
        if (/^-?(0|[1-9][0-9]*)$/.test(s) && String(Number(s)) === s)
            return Number(s);
        return s;
    }
    function __jhp_publish(obj) {
        Object.keys(obj).forEach(function (k) { userFuncs[k] = obj[k]; });
        return null;
    }
    function call_user_func(cb) {
        var args = Array.prototype.slice.call(arguments, 1);
        if (typeof cb === 'string') {
            var p = cb.indexOf('::');
            if (p > 0) {
                var c = G[cb.substring(0, p)], m = cb.substring(p + 2);
                if (!c) return null;
                if (typeof c[m] === 'function') return c[m].apply(null, args);
                if (c.prototype && typeof c.prototype[m] === 'function') return new c()[m].apply(null, args);
                return null;
            }
            var f = (typeof userFuncs[cb] === 'function') ? userFuncs[cb] : G[cb];
            return typeof f === 'function' ? f.apply(null, args) : null;
        }
        return cb.apply(null, args);
    }
    function call_user_func_array(cb, args) {
        return call_user_func.apply(null, [cb].concat(args || []));
    }

    /* ---- PCRE ------------------------------------------------------- */
    var _pregLastError = 0;
    function preg_last_error() { return _pregLastError; }
    function preg_replace_callback(pattern, cb, subject, limit) {
        var re = phpPatternToRegExp(pattern, 'g');
        var n = 0;
        function run(str) {
            return String(str).replace(re, function () {
                var m = Array.prototype.slice.call(arguments);
                var offset = m.pop();
                var whole = m.shift();
                if (limit && n >= limit) return whole;
                n++;
                m.unshift(whole);
                m.index = offset;
                var r = cb(m);
                return r === null || r === undefined ? '' : String(r);
            });
        }
        if (Array.isArray(subject)) return subject.map(run);
        return run(subject);
    }

    /* ---- hashing ---------------------------------------------------- */
    function hash_algos() { return ['md5', 'sha1', 'sha256', 'sha512']; }
    function hash_file(algo, path) {
        var data = file_get_contents(path);
        if (data === false) return false;
        return hash(algo, data);
    }
    function _hexXor(a, b) {
        var r = '';
        for (var i = 0; i < a.length; i += 2) {
            var x = parseInt(a.substr(i, 2), 16) ^ parseInt(b.substr(i, 2), 16);
            r += (x < 16 ? '0' : '') + x.toString(16);
        }
        return r;
    }
    function hash_pbkdf2(algo, password, salt, iterations, length, raw) {
        var pass = String(password), s = String(salt);
        iterations = Math.max(1, Number(iterations) || 0);
        length = length ? Number(length) : 0;
        var out2 = '', block = 1, i, rounds;
        do {
            var u = hash_hmac(algo, s + String.fromCharCode((block >>> 24) & 255) +
                              String.fromCharCode((block >>> 16) & 255) +
                              String.fromCharCode((block >>> 8) & 255) +
                              String.fromCharCode(block & 255), pass);
            if (u === false) return false;
            var t = u;
            for (i = 1; i < iterations; i++) {
                u = hash_hmac(algo, hex2bin(u), pass);
                t = _hexXor(t, u);
            }
            out2 += t;
            block++;
        } while (!length || out2.length < length * 2);
        if (length) out2 = out2.substring(0, length * 2);
        return raw ? hex2bin(out2) : out2;
    }
    function password_get_info(h) {
        var parts = String(h).split('$');
        if (parts.length < 5) return { algo: 0, algoName: '', options: {} };
        return { algo: 1, algoName: 'jhp-sha256', options: { cost: Number(parts[2]) || 0 } };
    }
    function password_needs_rehash(h, algo, opts) {
        var info = password_get_info(h);
        if (!info.algo) return true;
        var cost = (opts && opts.cost) || 10000;
        return Number(info.options.cost) !== Number(cost);
    }

    /* ---- date / time ------------------------------------------------ */
    function idate(fmt, ts) {
        var s = fmtDate(String(fmt).charAt(0), ts, false);
        var n = parseInt(s, 10);
        return isNaN(n) ? 0 : n;
    }
    function getdate(ts) {
        var stamp = ts === undefined ? Math.floor(Date.now() / 1000) : Math.floor(Number(ts));
        var p = _dateParts(stamp, false);
        return {
            0: stamp,
            seconds: p.s, minutes: p.i, hours: p.H,
            mday: p.d, wday: p.w, mon: p.m,
            year: p.Y, yday: p.yday,
            weekday: DAYS[p.w], month: MONTHS[p.m - 1]
        };
    }
    function cal_days_in_month(cal, month, year) {
        return new Date(Number(year), Number(month), 0).getDate();
    }

    /* ---- filesystem -------------------------------------------------- */
    function fgetc(h) {
        var c = J.fread(h, 1);
        return c === null || c === '' ? false : c;
    }
    function fgetcsv(h, len, sep, enc, esc) {
        var line = fgets(h);
        if (line === false) return false;
        line = String(line).replace(/\r?\n$/, '');
        return str_getcsv(line, sep, '"', esc);
    }
    function fputcsv(h, fields, sep, enc, esc) {
        sep = sep === undefined || sep === '' ? ',' : String(sep).charAt(0);
        var line = fields.map(function (f) {
            f = f === null || f === undefined ? '' : String(f);
            if (f.indexOf(sep) >= 0 || f.indexOf('"') >= 0 || f.indexOf('\n') >= 0 || f.indexOf('\r') >= 0)
                return '"' + f.replace(/"/g, '""') + '"';
            return f;
        }).join(sep) + '\n';
        return J.fwrite(h, line);
    }
    function tmpfile() {
        var p = J.tempnam(sys_get_temp_dir(), 'jhp');
        if (!p || p === false) return false;
        var h = J.fopen(p, 'w+b');
        if (h === false || h === null) return false;
        /* POSIX keeps the inode alive after unlink; Windows cannot, so the
           tmp file is left behind and cleaned by the OS temp policy */
        if (JHP_OS !== 'WINNT') J.unlink(p);
        return h;
    }
    function is_readable(p) { return J.access(String(p), 4); }
    function is_writable(p) { return J.access(String(p), 2); }
    function is_executable(p) { return J.access(String(p), 1); }
    function stat(p) { return J.stat(String(p), false); }
    function lstat(p) { return J.stat(String(p), true); }
    function fstat(h) { return J.fstat(h); }
    function fileperms(p) {
        var s = stat(p);
        return s === false ? false : s.mode;
    }
    function filetype(p) {
        var s = stat(p);
        if (s === false) return false;
        var m = s.mode & 61440;           /* 0170000 */
        if (m === 16384) return 'dir';    /* 0040000 */
        if (m === 40960) return 'link';   /* 0120000 */
        if (m === 8192) return 'char';    /* 0020000 */
        if (m === 24576) return 'block';  /* 0060000 */
        if (m === 4096) return 'fifo';    /* 0010000 */
        if (m === 49152) return 'socket'; /* 0140000 */
        return 'file';
    }
    function filectime(p) {
        var s = stat(p);
        return s === false ? false : s.ctime;
    }
    function fileatime(p) {
        var s = stat(p);
        return s === false ? false : s.atime;
    }
    function touch(p, mtime, atime) { return J.touch(String(p), mtime, atime); }
    function chmod(p, mode) { return J.chmod(String(p), mode); }
    function disk_free_space(p) { return J.diskFree(String(p)); }
    function symlink(target, linkpath) { return J.symlink(String(target), String(linkpath)); }
    function link(target, linkpath) { return J.link(String(target), String(linkpath)); }
    function readlink(p) { return J.readlink(String(p)); }
    function clearstatcache() { return null; }
    function fnmatch(pattern, string, flags) {
        flags = Number(flags) || 0;
        var p = String(pattern), s = String(string);
        var re = '', i = 0, pathname = (flags & 1) === 1, caseless = (flags & 16) === 16;
        while (i < p.length) {
            var c = p.charAt(i);
            if (c === '*') {
                if (pathname && p.charAt(i + 1) === '*') { re += '.*'; i += 2; continue; }
                re += pathname ? '[^/]*' : '.*';
            } else if (c === '?') {
                re += pathname ? '[^/]' : '.';
            } else if (c === '[') {
                var close = p.indexOf(']', i + 1);
                if (close < 0) { re += '\\['; }
                else {
                    var body = p.substring(i + 1, close);
                    if (body.charAt(0) === '!') body = '^' + body.substring(1);
                    re += '[' + body.replace(/\\/g, '\\\\') + ']';
                    i = close;
                }
            } else if (c === '\\') {
                re += '\\' + p.charAt(i + 1);
                i++;
            } else {
                re += c.replace(/[.+^${}()|[\]\\]/g, '\\$&');
            }
            i++;
        }
        try {
            return new RegExp('^' + re + '$', caseless ? 'i' : '').test(s);
        } catch (e) {
            return false;
        }
    }
    /* a small INI reader: sections, quoted values, comments, on/off words */
    function parse_ini_file(path, sections) {
        var text = file_get_contents(path);
        if (text === false) return false;
        var o = {}, cur = o;
        String(text).split(/\r?\n/).forEach(function (raw) {
            var line = raw.replace(/^\s+/, '');
            if (!line || line.charAt(0) === ';' || line.charAt(0) === '#') return;
            var sec = line.match(/^\[(.+)\]\s*(?:[;#].*)?$/);
            if (sec) {
                cur = o;
                if (sections) {
                    var parts = sec[1].split('.');
                    parts.forEach(function (p) {
                        if (typeof cur[p] !== 'object' || cur[p] === null) cur[p] = {};
                        cur = cur[p];
                    });
                }
                return;
            }
            var eq = line.indexOf('=');
            if (eq < 0) return;
            var k = line.substring(0, eq).trim();
            var v = line.substring(eq + 1);
            var hash = v.search(/\s[;#]/);
            if (hash >= 0) v = v.substring(0, hash);
            v = v.trim();
            if (v.length >= 2 && (v.charAt(0) === '"' || v.charAt(0) === "'") && v.charAt(v.length - 1) === v.charAt(0))
                v = v.substring(1, v.length - 1);
            else if (/^(true|on|yes)$/i.test(v)) v = '1';
            else if (/^(false|off|no|none|null)$/i.test(v)) v = '';
            cur[k] = v;
        });
        return o;
    }
    /* directory streams: PHP's opaque resource becomes a small ticket number */
    var _dirStreams = {}, _dirNext = 1;
    function opendir(path) {
        var list;
        try { list = J.scandir(String(path)); } catch (e) { return false; }
        if (list === null || list === undefined) return false;
        if (!Array.isArray(list)) return false;
        var id = _dirNext++;
        _dirStreams[id] = { list: ['.', '..'].concat(list), pos: 0 };
        return id;
    }
    function readdir(h) {
        var st = _dirStreams[h];
        if (!st) return false;
        if (st.pos >= st.list.length) return false;
        return st.list[st.pos++];
    }
    function rewinddir(h) {
        var st = _dirStreams[h];
        if (!st) return false;
        st.pos = 0;
        return true;
    }
    function closedir(h) {
        if (!_dirStreams[h]) return false;
        delete _dirStreams[h];
        return true;
    }
    function dir(path) {
        var h = opendir(path);
        if (h === false) return false;
        return {
            handle: h,
            path: String(path),
            read: function () { return readdir(h); },
            rewind: function () { return rewinddir(h); },
            close: function () { return closedir(h); }
        };
    }

    /* ---- program execution ------------------------------------------ */
    function escapeshellarg(s) {
        s = String(s);
        if (JHP_OS === 'WINNT')
            return '"' + s.replace(/"/g, ' ') + '"';
        return "'" + s.replace(/'/g, "'\\''") + "'";
    }
    function escapeshellcmd(s) {
        return String(s).replace(/[#&;`|*?~<>^()\[\]{}$\\\x0A\xFF"']/g, '\\$&');
    }
    function shell_exec(cmd) {
        var r = J.exec(String(cmd));
        return r === false ? null : r.out;
    }
    function exec(cmd, output, code) {
        var r = J.exec(String(cmd));
        if (r === false) return false;
        var lines = r.out === '' ? [] : r.out.replace(/\n$/, '').split('\n');
        if (Array.isArray(output)) {
            output.length = 0;
            lines.forEach(function (l) { output.push(l); });
        }
        if (code && typeof code === 'object') code.value = r.code;
        return lines.length ? lines[lines.length - 1] : '';
    }
    function system(cmd, code) {
        var r = J.exec(String(cmd));
        if (r === false) return false;
        if (r.out) out(r.out);
        if (code && typeof code === 'object') code.value = r.code;
        return r.out.replace(/\n$/, '');
    }
    function passthru(cmd, code) {
        var r = J.exec(String(cmd));
        if (r === false) return false;
        if (r.out) out(r.out);
        if (code && typeof code === 'object') code.value = r.code;
        return null;
    }

    /* ---- error handling --------------------------------------------- */
    var _errorLevel = 32767, _errorHandlers = [], _lastError = null;
    function error_reporting(level) {
        var old = _errorLevel;
        if (level !== undefined) _errorLevel = Number(level) | 0;
        return old;
    }
    function set_error_handler(cb) { _errorHandlers.push(cb); return true; }
    function restore_error_handler() {
        if (_errorHandlers.length) _errorHandlers.pop();
        return true;
    }
    function error_get_last() { return _lastError; }
    function error_clear_last() { _lastError = null; return null; }

    /* ---- misc -------------------------------------------------------- */
    function php_sapi_name() { return J.sapi(); }

    /* ---- PHP extension host (optional) -------------------------------
       JHP's own library is JavaScript; but PHP's bundled/PECL extensions are
       compiled against the Zend API and cannot be re-implemented per release.
       When a PHP runtime directory is configured (jhp.php_host.dir or
       --php-host=DIR) JHP loads that official php8ts.dll and borrows it purely
       as an extension host: PHP starts up privately, loads the requested
       php_*.dll files through their normal `extension=` lines, and the calls
       below cross the boundary as JSON. Without a host everything stays off. */
    function php_host_info() {
        var info = {
            active: !!J.phphostActive(),
            version: J.phphostVersion ? String(J.phphostVersion() || '') : '',
            extensions: [],
            error: ''
        };
        if (info.active) {
            try { info.extensions = JSON.parse(J.phphostExtensions()); }
            catch (e) { info.extensions = []; }
        } else {
            info.error = J.phphostError ? String(J.phphostError() || '') : '';
            if (!info.error) {
                info.error = 'PHP extension host not configured ' +
                    '(set jhp.php_host.dir in jhp.ini or pass --php-host=DIR)';
            }
        }
        return info;
    }
    function php_host_start(dir, ext) {
        J.phphostStart(String(dir), ext == null ? '' : String(ext));
        return php_host_info();
    }
    /* PHP strings are byte strings while JSON is text, so values come back
       tagged: s = base64 bytes, n = number, b = bool, z = null, a = array
       (list of [key, value] pairs), o = object (class name only). */
    function _php_value(node) {
        if (!node || typeof node !== 'object') return null;
        switch (node.t) {
        case 's': return base64_decode(node.v);
        case 'n': return node.v;
        case 'b': return !!node.v;
        case 'a': {
            var pairs = node.v || [], out = {}, list = true, i;
            for (i = 0; i < pairs.length; i++) {
                if (pairs[i][0] !== i) list = false;
                out[pairs[i][0]] = _php_value(pairs[i][1]);
            }
            if (list) {
                var arr = [];
                for (i = 0; i < pairs.length; i++) arr.push(out[i]);
                return arr;
            }
            return out;
        }
        default: return null;
        }
    }
    /* Direct loading: JHP exports the Zend API itself, so an official
       php_*.dll can be loaded without any PHP runtime beside it.  When the
       function lives in a directly loaded extension it wins; the php8ts.dll
       host below stays as the fallback for extensions that need the full
       engine (streams, objects, callbacks). */
    function php_ext_load(name, dir) {
        J.phpextLoad(dir == null ? '' : String(dir), String(name));
        return php_ext_info();
    }
    function php_ext_info() {
        var info = { mode: 'none', loaded: 0, modules: [], error: '' };
        if (J.phpextReady && J.phpextReady()) {
            var d = JSON.parse(String(J.phpextInfo()));
            info.mode = 'direct';
            info.loaded = d.loaded || 0;
            info.modules = d.modules || [];
        }
        if (J.phphostActive && J.phphostActive()) info.mode += '+host';
        info.error = J.phpextError ? String(J.phpextError() || '') : '';
        return info;
    }
    function php_ext_unload() { if (J.phpextShutdown) J.phpextShutdown(); }
    /* JS value -> {"t":..,"v":..}; strings travel as base64 so byte strings
       survive the trip through JSON */
    function _php_arg(v) {
        if (v === null || v === undefined) return { t: 'z' };
        if (typeof v === 'boolean') return { t: 'b', v: v };
        if (typeof v === 'number') {
            return (v === Math.floor(v) && Math.abs(v) < 9007199254740992)
                ? { t: 'n', v: String(v) } : { t: 'd', v: String(v) };
        }
        if (Array.isArray(v)) return { t: 'a', v: v.map(_php_arg) };
        if (typeof v === 'object' && v !== null && typeof v.b64 === 'string')
            return { t: 's', v: String(v.b64) };     /* already base64 bytes */
        return { t: 's', v: base64_encode(String(v)) };
    }
    /* direct-path result decoder: arrays come as [{k|i, v}] entries */
    function _pext_value(node) {
        if (!node || typeof node !== 'object') return null;
        switch (node.t) {
        case 's': return base64_decode(node.v);
        case 'n': return Number(node.v);
        case 'd': return Number(node.v);
        case 'b': return !!node.v;
        case 'a': {
            var entries = node.v || [], list = true, out = {}, arr = [], i;
            for (i = 0; i < entries.length; i++) {
                var e = entries[i];
                if (e.k === undefined) { arr.push(_pext_value(e.v)); }
                else { list = false; out[e.k] = _pext_value(e.v); }
            }
            if (!list) return out;
            /* mixed: keys win over positions */
            for (i = 0; i < entries.length; i++) {
                if (entries[i].k !== undefined) return out;
            }
            return arr;
        }
        default: return null;
        }
    }
    function php_ext_call(name, ...args) {
        if (J.phpextCall) {
            var direct = J.phpextCall(String(name), JSON.stringify(args.map(_php_arg)));
            var d = JSON.parse(String(direct));
            if (d && (d.ok || !/is not provided by any loaded extension/.test(String(d.error || '')))) {
                if (!d.ok) throw new Error('php_ext_call(): ' + d.error);
                return _pext_value(d.result);
            }
        }
        var raw = J.phphostCall(String(name), JSON.stringify(args));
        var r = JSON.parse(String(raw));
        if (!r || !r.ok) {
            throw new Error('php_ext_call(): ' + ((r && r.error) ? r.error : 'call failed'));
        }
        return _php_value(r.r);
    }
    /* byte-exact variant: PHP byte strings come back as base64 text, and an
       argument written as {b64: '...'} is decoded to those raw bytes on the
       PHP side. Use this pair for compressed/encrypted payloads:
         var c = php_ext_call_bytes('bzcompress', 'hello');   // base64
         php_ext_call('bzdecompress', {b64: c});              // 'hello' */
    function php_ext_call_bytes(name, ...args) {
        if (J.phpextCall) {
            var direct = J.phpextCall(String(name), JSON.stringify(args.map(_php_arg)));
            var d = JSON.parse(String(direct));
            if (d && (d.ok || !/is not provided by any loaded extension/.test(String(d.error || '')))) {
                if (!d.ok) throw new Error('php_ext_call_bytes(): ' + d.error);
                if (d.result && d.result.t === 's') return d.result.v;   /* base64, untouched */
                return _pext_value(d.result);
            }
        }
        var raw = J.phphostCall(String(name), JSON.stringify(args));
        var r = JSON.parse(String(raw));
        if (!r || !r.ok) {
            throw new Error('php_ext_call_bytes(): ' + ((r && r.error) ? r.error : 'call failed'));
        }
        if (r.r && r.r.t === 's') return r.r.v;   /* base64, untouched */
        return _php_value(r.r);
    }
    /* the snippet runs inside try/catch so an uncaught PHP exception comes back
       as text (with its class and line) instead of an empty string */
    function php_eval(code) {
        return J.phphostEval('try {\n' + String(code) +
            '\n} catch (Throwable $__jhp_e) { echo get_class($__jhp_e), ": ", ' +
            '$__jhp_e->getMessage(), " (line ", $__jhp_e->getLine(), ")"; }');
    }

    function phpversion(ext) {
        if (ext === undefined) return JHP_VERSION;
        var name = String(ext).toLowerCase();
        if (name === 'jhp') return JHP_VERSION;
        /* an extension PHP loaded for us owns its own version string */
        if (J.phphostActive && J.phphostActive()) {
            try {
                var v = php_ext_call('phpversion', name);
                if (v !== false && v !== null && v !== undefined) return String(v);
            } catch (e) { /* not loaded there either */ }
        }
        return false;
    }
    function version_compare(a, b, op) {
        function canon(v) {
            var parts = String(v).replace(/[_-]/g, '.').replace(/\+/g, '.')
                .replace(/(\d)([A-Za-z])/g, '$1.$2')
                .replace(/([A-Za-z])(\d)/g, '$1.$2')
                .split('.');
            var out2 = [];
            parts.forEach(function (p) {
                var l = p.toLowerCase();
                if (!p) return;
                if (l === 'dev') out2.push({ k: 0, v: 0 });
                else if (l === 'alpha' || l === 'a') out2.push({ k: 0, v: 1 });
                else if (l === 'beta' || l === 'b') out2.push({ k: 0, v: 2 });
                else if (l === 'rc') out2.push({ k: 0, v: 3 });
                else if (l === '#') out2.push({ k: 0, v: 4 });
                else if (l === 'pl' || l === 'p') out2.push({ k: 2, v: 0 });
                else if (/^\d+$/.test(p)) out2.push({ k: 1, v: parseInt(p, 10) });
                else out2.push({ k: 0, v: 5, s: l });
            });
            return out2;
        }
        var x = canon(a), y = canon(b), i, cmp = 0;
        var n = Math.max(x.length, y.length);
        for (i = 0; i < n && cmp === 0; i++) {
            var p = i < x.length ? x[i] : { k: 1, v: 0 };
            var q = i < y.length ? y[i] : { k: 1, v: 0 };
            if (p.k !== q.k) { cmp = p.k < q.k ? -1 : 1; break; }
            if (p.v !== q.v) { cmp = p.v < q.v ? -1 : 1; break; }
        }
        if (op === undefined || op === null) return cmp;
        switch (String(op)) {
        case '<': case 'lt': return cmp < 0;
        case '<=': case 'le': return cmp <= 0;
        case '>': case 'gt': return cmp > 0;
        case '>=': case 'ge': return cmp >= 0;
        case '==': case 'eq': return cmp === 0;
        case '!=': case '<>': case 'ne': return cmp !== 0;
        default: return null;
        }
    }
    function connection_status() { return 0; }
    function crypt(password, salt) { return J.crypt(String(password), String(salt)); }
    function sha512(s) { return J.sha512(String(s)); }
    /* Compressed data is returned/accepted as base64 text: JHP strings are
       UTF-8, so raw bytes cannot cross the JS boundary. */
    function gzcompress(data, level) { void level; return J.gzCompress(String(data)); }
    function gzuncompress(data, maxlen) { void maxlen; return J.gzUncompress(String(data)); }
    function gzencode(data, level) { void level; return J.gzEncode(String(data)); }
    function gzdecode(data, maxlen) { void maxlen; return J.gzDecode(String(data)); }
    function zlib_encode(data, enc) { void enc; return J.gzCompress(String(data)); }
    function zlib_decode(data, maxlen) { void maxlen; return J.gzUncompress(String(data)); }
    function gzinflate(data) { return J.inflateRaw(String(data)); }
    function gzdeflate(data, level) { void level; return J.deflateRaw(String(data)); }

    /* ---- sockets, DNS and HTTP --------------------------------------- */
    function gethostbyname(host) { return J.gethostbyname(String(host)); }
    function gethostbyaddr(ip) { return J.gethostbyaddr(String(ip)); }
    function checkdnsrr(host, type) { return J.checkdnsrr(String(host), type ? String(type) : 'A'); }
    function fsockopen(host, port, errno, errstr, timeout) {
        void errno; void errstr;
        var h = J.fsockopen(String(host), Number(port) || 0, Number(timeout) || 0);
        return h === false ? false : h;
    }
    function pfsockopen(host, port, errno, errstr, timeout) {
        void errno; void errstr;
        var h = J.pfsockopen(String(host), Number(port) || 0, Number(timeout) || 0);
        return h === false ? false : h;
    }
    function stream_get_contents(handle, maxlen, offset) {
        if (offset) fseek(handle, Number(offset), 0);
        var left = (maxlen === undefined || maxlen === null || Number(maxlen) < 0) ? -1 : Number(maxlen);
        var out = '';
        for (;;) {
            var want = left < 0 ? 8192 : (left === 0 ? 0 : Math.min(8192, left));
            if (want === 0) break;
            var chunk = fread(handle, want);
            if (chunk === false || chunk === null || chunk === '') break;
            out += chunk;
            if (left > 0) left -= chunk.length;
        }
        return out;
    }
    function get_headers(url, format) {
        var r = J.httpFetch(String(url), 'GET', '', '', 10000);
        if (r === false) return false;
        var lines = ['HTTP/1.1 ' + r.status + ' ' + r.statusText];
        for (var i = 0; i < r.headers.length; i++) lines.push(r.headers[i]);
        if (Number(format) === 1) return lines;
        var out = {0: lines[0]};
        for (var j = 1; j < lines.length; j++) {
            var idx = lines[j].indexOf(':');
            if (idx <= 0) continue;
            var k = lines[j].substring(0, idx), v = lines[j].substring(idx + 1).replace(/^ /, '');
            if (out[k] === undefined) out[k] = v;
            else if (Array.isArray(out[k])) out[k].push(v);
            else out[k] = [out[k], v];
        }
        return out;
    }

    /* ---- processes ---------------------------------------------------- */
    function proc_open(command, spec, pipes) {
        return J.procOpen(String(command), spec || {}, pipes || {});
    }
    function proc_close(process) { return J.procClose(Number(process)); }

    /* ---- variable handling -------------------------------------------- */
    /* JHP has no per-frame symbol table reachable from a function, so these
       work on the global namespace (where plain template code lives) and also
       accept explicit objects. */
    function get_defined_vars() {
        var out = {};
        for (var k in G) {
            if (!Object.prototype.hasOwnProperty.call(G, k)) continue;
            if (k === 'G' || k === 'J' || k === 'api') continue;
            out[k] = G[k];
        }
        return out;
    }
    function compact() {
        var out = {};
        for (var i = 0; i < arguments.length; i++) {
            var a = arguments[i];
            if (a === null || a === undefined) continue;
            if (typeof a === 'string') {
                if (Object.prototype.hasOwnProperty.call(G, a)) out[a] = G[a];
            } else if (typeof a === 'object') {
                if (Array.isArray(a)) {
                    for (var j = 0; j < a.length; j++)
                        if (typeof a[j] === 'string' && Object.prototype.hasOwnProperty.call(G, a[j]))
                            out[a[j]] = G[a[j]];
                } else {
                    for (var k in a)
                        if (Object.prototype.hasOwnProperty.call(a, k)) out[k] = a[k];
                }
            }
        }
        return out;
    }
    function __jhp_compact(obj) {
        var out = {};
        for (var k in obj)
            if (Object.prototype.hasOwnProperty.call(obj, k) && obj[k] !== undefined)
                out[k] = obj[k];
        return out;
    }
    function extract(src) {
        if (src === null || typeof src !== 'object') return 0;
        var n = 0;
        for (var k in src) {
            if (!Object.prototype.hasOwnProperty.call(src, k)) continue;
            G[k] = src[k];
            n++;
        }
        return n;
    }

    /* ---- interfaces (registered abstract contracts) -------------------- */
    var _jhp_interfaces = {};
    function jhp_declare_interface(name) {
        _jhp_interfaces[String(name).toLowerCase()] = true;
        return true;
    }
    function interface_exists(name, autoload) {
        void autoload;
        var k = String(name).toLowerCase();
        return _jhp_interfaces[k] === true || typeof G[String(name)] === 'function';
    }

    /* ---- argument reflection helpers (rewritten by the compiler) -------- */
    /* The compiler rewrites calls to these three into the enclosing
       function's `arguments`, so they only run when referenced indirectly. */
    function func_get_args() { return []; }
    function func_num_args() { return 0; }
    function func_get_arg(i) { void i; return false; }
    function __jhp_args(a) { return a ? Array.prototype.slice.call(a) : []; }
    function __jhp_nargs(a) { return a ? a.length : 0; }
    function __jhp_arg(a, i) {
        i = Number(i);
        if (!a || i < 0 || i >= a.length) return false;
        return a[i];
    }

    /* ---- metaphone ----------------------------------------------------- */
    /* Classic Lawrence Philips algorithm, tuned against PHP's metaphone():
       doubled input letters collapse (except C), vowels only sound at the
       start, GH becomes F unless it ends a "bough/dough/though" word. */
    function metaphone(word) {
        var w = String(word).toUpperCase().replace(/[^A-Z]/g, '');
        if (!w) return '';
        var n = w.length, i = 0, out = '';
        function at(k) { return k >= 0 && k < n ? w.charAt(k) : ''; }
        function isVowel(k) { return k >= 0 && k < n && 'AEIOU'.indexOf(w.charAt(k)) >= 0; }
        function emit(c) { out += c; }
        if (w.substr(0, 2) === 'AE' || w.substr(0, 2) === 'GN' || w.substr(0, 2) === 'KN' ||
            w.substr(0, 2) === 'PN' || w.substr(0, 2) === 'WR') i = 1;
        else if (at(0) === 'X') { emit('S'); i = 1; }
        else if (w.substr(0, 2) === 'WH') { emit('W'); i = 2; }
        for (; i < n; i++) {
            var c = at(i), prev = at(i - 1), next = at(i + 1), next2 = at(i + 2);
            if (i > 0 && c === prev && c !== 'C') continue;   /* collapsed doubles */
            switch (c) {
            case 'A': case 'E': case 'I': case 'O': case 'U':
                if (i === 0 || out === '') emit(c);
                break;
            case 'B':
                if (prev !== 'M') emit('B');    /* -mb- is silent */
                break;
            case 'C':
                if (next === 'I' && next2 === 'A') { emit('X'); i++; }
                else if (next === 'H') { emit('X'); i++; }
                else if (prev === 'S' && (next === 'E' || next === 'I' || next === 'Y')) { /* silent */ }
                else if (next === 'I' || next === 'E' || next === 'Y') emit('S');
                else emit('K');
                break;
            case 'D':
                if (next === 'G' && (next2 === 'E' || next2 === 'I' || next2 === 'Y')) { emit('J'); i += 2; }
                else emit('T');
                break;
            case 'F': emit('F'); break;
            case 'G':
                if (next === 'H') {
                    if (i + 2 >= n) {
                        var p3 = at(i - 2);
                        if (prev === 'U' && (p3 === 'B' || p3 === 'D' || p3 === 'H')) { /* silent */ }
                        else emit('F');
                    } else if (!isVowel(i + 2)) {
                        emit('F');
                    }
                    i++;
                } else if (next === 'N') {
                    /* -gn- drops the g but keeps the n */
                } else if (next === 'I' || next === 'E' || next === 'Y') {
                    emit('J');
                } else {
                    emit('K');
                }
                break;
            case 'H':
                if (!isVowel(i - 1) && isVowel(i + 1)) emit('H');
                break;
            case 'J': emit('J'); break;
            case 'K':
                if (prev !== 'C') emit('K');
                break;
            case 'L': emit('L'); break;
            case 'M': emit('M'); break;
            case 'N': emit('N'); break;
            case 'P':
                if (next === 'H') { emit('F'); i++; } else emit('P');
                break;
            case 'Q': emit('K'); break;
            case 'R': emit('R'); break;
            case 'S':
                if (next === 'H') { emit('X'); i++; }
                else if (next === 'I' && (next2 === 'O' || next2 === 'A')) { emit('X'); i++; }
                else emit('S');
                break;
            case 'T':
                if (next === 'C' && next2 === 'H') { /* silent, as in "dutch" */ }
                else if (next === 'H') { emit('0'); i++; }
                else if (next === 'I' && (next2 === 'O' || next2 === 'A')) { emit('X'); i++; }
                else emit('T');
                break;
            case 'V': emit('F'); break;
            case 'W':
                if (isVowel(i + 1)) emit('W');
                break;
            case 'X': emit('KS'); break;
            case 'Y':
                if (isVowel(i + 1)) emit('Y');
                break;
            case 'Z': emit('S'); break;
            default: break;
            }
        }
        return out;
    }

    function sys_getloadavg() {
        var l = J.loadavg();
        return (l && l.length) ? l : false;
    }
    function chown(p, user) { return J.chown(String(p), Number(user) || 0); }
    function headers_list() {
        var h = J.headers();
        return Array.isArray(h) ? h : [];
    }
    function phpinfo() { return jhpinfo(); }

    /* ---- ctype ------------------------------------------------------- */
    function _ctypeStr(v) {
        if (typeof v === 'number') v = String.fromCharCode(v);
        return v === null || v === undefined ? '' : String(v);
    }
    function ctype_digit(v) { var s = _ctypeStr(v); return s.length > 0 && /^[0-9]+$/.test(s); }
    function ctype_alpha(v) { var s = _ctypeStr(v); return s.length > 0 && /^[A-Za-z]+$/.test(s); }
    function ctype_alnum(v) { var s = _ctypeStr(v); return s.length > 0 && /^[A-Za-z0-9]+$/.test(s); }
    function ctype_space(v) { var s = _ctypeStr(v); return s.length > 0 && /^[ \t\n\r\v\f]+$/.test(s); }
    function ctype_upper(v) { var s = _ctypeStr(v); return s.length > 0 && /^[A-Z]+$/.test(s); }
    function ctype_lower(v) { var s = _ctypeStr(v); return s.length > 0 && /^[a-z]+$/.test(s); }
    function ctype_punct(v) { var s = _ctypeStr(v); return s.length > 0 && /^[!-\/:-@\[-`{-~]+$/.test(s); }
    function ctype_xdigit(v) { var s = _ctypeStr(v); return s.length > 0 && /^[0-9A-Fa-f]+$/.test(s); }

    /* ---- filter ------------------------------------------------------ */
    var _FILTERS = {
        'int': 257, 'boolean': 258, 'float': 259, 'regexp': 272,
        'url': 273, 'email': 274, 'ip': 275,
        'unsafe_raw': 516, 'string': 513, 'special_chars': 515,
        'email_s': 517, 'url_s': 518, 'number_int': 519, 'number_float': 520
    };
    function filter_list() {
        return ['int', 'boolean', 'float', 'regexp', 'url', 'email', 'ip',
                'unsafe_raw', 'string', 'special_chars', 'email_s', 'url_s',
                'number_int', 'number_float'];
    }
    function _filterSanitize(value, f) {
        var s = String(value === null || value === undefined ? '' : value);
        switch (f) {
        case 522:                             /* FULL_SPECIAL_CHARS */
        case 515:                             /* SPECIAL_CHARS */
            return s.replace(/[&<>"']/g, function (c) {
                return { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c];
            });
        case 513:                             /* STRING (deprecated in PHP 8.1) */
            return s.replace(/[<>"']/g, '');
        case 517: return s.replace(/[^A-Za-z0-9!#$%&'*+\-\/=?^_`{|}~@.\[\]]/g, '');
        case 518: return s.replace(/[^A-Za-z0-9\-._~:\/?#\[\]@!$&'()*+,;=%]/g, '');
        case 519: return s.replace(/[^0-9+\-]/g, '');
        case 520: return s.replace(/[^0-9+\-.,]/g, '');
        default:  return s;
        }
    }
    function filter_var(value, filtertype, opts) {
        filtertype = filtertype === undefined || filtertype === null ? 516 : Number(filtertype);
        var fail = (opts && (Number(opts.flags) & 134217728)) ? null : false;
        var s = value === null || value === undefined ? '' : String(value);
        switch (filtertype) {
        case 257:                             /* VALIDATE_INT */
            if (!/^\s*[+-]?[0-9]+\s*$/.test(s)) return fail;
            var n = parseInt(s, 10);
            if (opts && opts.min_range !== undefined && n < opts.min_range) return fail;
            if (opts && opts.max_range !== undefined && n > opts.max_range) return fail;
            return n;
        case 259:                             /* VALIDATE_FLOAT */
            if (!/^\s*[+-]?(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?\s*$/.test(s)) return fail;
            return parseFloat(s);
        case 258:                             /* VALIDATE_BOOLEAN */
            var l = s.toLowerCase();
            if (l === '1' || l === 'true' || l === 'on' || l === 'yes') return true;
            if (l === '0' || l === 'false' || l === 'off' || l === 'no' || l === '') return false;
            return fail;
        case 274:                             /* VALIDATE_EMAIL */
            return /^[^\s@]+@[^\s@.]+(\.[^\s@.]+)+$/.test(s) ? s : fail;
        case 273:                             /* VALIDATE_URL */
            return /^[a-z][a-z0-9+.\-]*:\/\/[^\s]+$/i.test(s) ? s : fail;
        case 275:                             /* VALIDATE_IP */
            if (/^(\d{1,3}\.){3}\d{1,3}$/.test(s)) {
                var ok = s.split('.').every(function (o) { return Number(o) <= 255; });
                return ok ? s : fail;
            }
            return /^[0-9a-f:]+$/i.test(s) && s.indexOf(':') >= 0 ? s : fail;
        case 272:                             /* VALIDATE_REGEXP */
            if (!opts || !opts.regexp) return fail;
            try { return phpPatternToRegExp(String(opts.regexp)).test(s) ? s : fail; }
            catch (e) { return fail; }
        default:
            return _filterSanitize(value, filtertype);
        }
    }
    function _filterInput(type) {
        switch (Number(type)) {
        case 1: return G.$_GET || {};
        case 2: return G.$_POST || {};
        case 4: return G.$_COOKIE || {};
        case 5: return G.$_SERVER || {};
        case 0: return G.$_ENV || {};
        default: return {};
        }
    }
    function filter_input(type, name, filtertype, opts) {
        var src = _filterInput(type);
        if (!Object.prototype.hasOwnProperty.call(src, String(name))) return null;
        return filter_var(src[String(name)], filtertype, opts);
    }
    function filter_has_var(type, name) {
        var src = _filterInput(type);
        return Object.prototype.hasOwnProperty.call(src, String(name));
    }

    /* ---- small gaps that PHP scripts rely on ---- */
    /* PHP's array() construct with positional values; keyed pairs are written
       with the normal JS object/array literal syntax instead */
    function array() {
        return Array.prototype.slice.call(arguments);
    }
    function md5_file(path) {
        var data = file_get_contents(path);
        return data === false ? false : J.md5(data);
    }
    function sha1_file(path) {
        var data = file_get_contents(path);
        return data === false ? false : J.sha1(data);
    }
    function hash_equals(a, b) {
        a = String(a); b = String(b);
        if (a.length !== b.length) return false;
        var diff = 0;
        for (var i = 0; i < a.length; i++) diff |= a.charCodeAt(i) ^ b.charCodeAt(i);
        return diff === 0;
    }
    function array_is_list(a) {
        if (!Array.isArray(a)) return false;
        return true;
    }
    function array_key_first(a) {
        var k = Object.keys(a);
        return k.length ? k[0] : null;
    }
    function array_key_last(a) {
        var k = Object.keys(a);
        return k.length ? k[k.length - 1] : null;
    }
    function vsprintf(fmt, args) {
        return sprintf.apply(null, [fmt].concat(args));
    }
    function json_last_error() { return 0; }
    function json_last_error_msg() { return 'No error'; }
    function preg_grep(pattern, input) {
        var re = phpPatternToRegExp(pattern, '');
        if (Array.isArray(input)) {
            return input.filter(function (v) { re.lastIndex = 0; return re.test(String(v)); });
        }
        var r = {};
        Object.keys(input).forEach(function (k) {
            re.lastIndex = 0;
            if (re.test(String(input[k]))) r[k] = input[k];
        });
        return r;
    }
    function header_remove(name) { J.headerRemove(name === undefined ? null : String(name)); return null; }
    function jhpinfo() {
        out('JHP ' + JHP_VERSION + ' (' + JHP_BUILD + ')\n');
        out('PHP-like runtime on QuickJS\n\n');
        out('Configuration\n');
        out('  extension_dir => ' + J.ini('jhp.extension_dir') + '\n');
        out('  include_path  => ' + J.ini('jhp.include_path') + '\n');
        out('  max_execution_time => ' + J.ini('jhp.max_execution_time') + '\n');
        out('  memory_limit  => ' + J.ini('jhp.memory_limit') + '\n');
        out('  display_errors => ' + J.ini('jhp.display_errors') + '\n');
        out('  error_log     => ' + J.ini('jhp.error_log') + '\n');
        out('Extensions\n');
        get_loaded_extensions().forEach(function (m) { out('  ' + m + '\n'); });
        out('Environment\n');
        Object.keys(G.$_SERVER || {}).sort().forEach(function (k) {
            out('  ' + k + ' => ' + G.$_SERVER[k] + '\n');
        });
        return null;
    }


    /* ------------------------------------------------------------------ */
    /* PHP compatibility pack: the odds and ends scripts reach for         */
    /* ------------------------------------------------------------------ */
    function array_pad(a, size, value) {
        var out2 = a.slice ? a.slice() : Object.assign({}, a);
        var n = Math.abs(size) - (a.length || 0);
        for (var i = 0; i < n; i++) {
            if (size > 0) out2.push(value); else out2.unshift(value);
        }
        return out2;
    }
    function array_product(a) {
        return Object.keys(a).reduce(function (p, k) { return p * Number(a[k]); }, 1);
    }
    function array_rand(a, n) {
        var keys = Object.keys(a);
        if (n === undefined || n === 1) return keys[Math.floor(Math.random() * keys.length)];
        keys.sort(function () { return Math.random() - 0.5; });
        return keys.slice(0, n);
    }
    function array_splice(a, offset, len, replacement) {
        offset = offset || 0;
        if (offset < 0) offset = Math.max(0, a.length + offset);
        if (len === undefined) len = a.length - offset;
        var removed = a.splice.apply(a, [offset, len].concat(replacement === undefined ? [] : [].concat(replacement)));
        return removed;
    }
    function _sortedKeys(o, desc, byKey) {
        var keys = Object.keys(o);
        keys.sort(function (x, y) {
            var a1 = byKey ? x : o[x], b1 = byKey ? y : o[y];
            if (typeof a1 === 'number' && typeof b1 === 'number') return desc ? b1 - a1 : a1 - b1;
            a1 = String(a1); b1 = String(b1);
            return desc ? (a1 < b1 ? 1 : a1 > b1 ? -1 : 0) : (a1 < b1 ? -1 : a1 > b1 ? 1 : 0);
        });
        return keys;
    }
    function _rebuild(o, keys, keepKeys) {
        var isArr = Array.isArray(o), out2 = isArr ? [] : {};
        keys.forEach(function (k) {
            if (isArr) out2.push(o[k]);
            else out2[k] = o[k];
        });
        Object.keys(o).forEach(function (k) { delete o[k]; });
        Object.keys(out2).forEach(function (k) { o[k] = out2[k]; });
        return true;
    }
    function asort(a) { return _rebuild(a, _sortedKeys(a, false, false), false); }
    function arsort(a) { return _rebuild(a, _sortedKeys(a, true, false), false); }
    function ksort(a) { return _rebuild(a, _sortedKeys(a, false, true), true); }
    function krsort(a) { return _rebuild(a, _sortedKeys(a, true, true), true); }

    var arrayPtr = new WeakMap();
    function _ptrState(a) {
        var st = arrayPtr.get(a);
        if (!st) { st = { keys: Object.keys(a), pos: 0 }; arrayPtr.set(a, st); }
        return st;
    }
    function reset(a) { var st = _ptrState(a); st.keys = Object.keys(a); st.pos = 0; return current(a); }
    function current(a) { var st = _ptrState(a); return st.keys.length ? a[st.keys[st.pos]] : false; }
    function key(a) { var st = _ptrState(a); return st.keys.length ? st.keys[st.pos] : null; }
    function next(a) { var st = _ptrState(a); st.pos = Math.min(st.pos + 1, st.keys.length); return current(a); }
    function prev(a) { var st = _ptrState(a); st.pos = Math.max(st.pos - 1, 0); return current(a); }
    function end(a) { var st = _ptrState(a); st.pos = Math.max(0, st.keys.length - 1); return current(a); }

    function chr(n) { return String.fromCharCode(Number(n) & 0xff); }
    function ord(s) { s = String(s); return s.length ? s.charCodeAt(0) & 0xff : 0; }
    function strcmp(a, b) {
        a = String(a); b = String(b);
        return a === b ? 0 : (a < b ? -1 : 1);
    }
    function strncmp(a, b, n) { return strcmp(String(a).substr(0, n), String(b).substr(0, n)); }
    function strcasecmp(a, b) { return strcmp(String(a).toLowerCase(), String(b).toLowerCase()); }
    function strncasecmp(a, b, n) {
        return strcmp(String(a).substr(0, n).toLowerCase(), String(b).substr(0, n).toLowerCase());
    }
    function stristr(h, n, before) {
        h = String(h); n = String(n);
        var i = h.toLowerCase().indexOf(n.toLowerCase());
        if (i < 0) return false;
        return before ? h.substr(0, i) : h.substr(i);
    }
    function quotemeta(s) { return String(s).replace(/([.\\+*?\[\]^$(){}=!<>|:\-#\/])/g, '\\$1'); }
    function levenshtein(a, b) {
        a = String(a); b = String(b);
        var m = a.length, n = b.length, prevRow = [], i, j;
        for (j = 0; j <= n; j++) prevRow[j] = j;
        for (i = 1; i <= m; i++) {
            var row = [i];
            for (j = 1; j <= n; j++) {
                var cost = a.charAt(i - 1) === b.charAt(j - 1) ? 0 : 1;
                row[j] = Math.min(prevRow[j] + 1, row[j - 1] + 1, prevRow[j - 1] + cost);
            }
            prevRow = row;
        }
        return prevRow[n];
    }
    function similar_text(a, b, percent) {
        a = String(a); b = String(b);
        var m = a.length, n = b.length, dp = [], i, j;
        for (i = 0; i <= m; i++) { dp[i] = []; for (j = 0; j <= n; j++) dp[i][j] = 0; }
        for (i = 1; i <= m; i++)
            for (j = 1; j <= n; j++)
                dp[i][j] = a.charAt(i - 1) === b.charAt(j - 1) ? dp[i - 1][j - 1] + 1
                                                              : Math.max(dp[i - 1][j], dp[i][j - 1]);
        var common = dp[m][n];
        if (percent) percent.value = (m + n) ? common * 200 / (m + n) : 0;
        return common;
    }
    function soundex(s) {
        s = String(s).toUpperCase().replace(/[^A-Z]/g, '');
        if (!s) return '';
        var map = { B: 1, F: 1, P: 1, V: 1, C: 2, G: 2, J: 2, K: 2, Q: 2, S: 2, X: 2, Z: 2,
                    D: 3, T: 3, L: 4, M: 5, N: 5, R: 6 };
        var out2 = s.charAt(0), last = map[s.charAt(0)] || 0;
        for (var i = 1; i < s.length && out2.length < 4; i++) {
            var code = map[s.charAt(i)] || 0;
            if (code && code !== last) out2 += code;
            last = code;
        }
        while (out2.length < 4) out2 += '0';
        return out2;
    }
    function gmmktime(h, m, s2, mo, d, y) {
        return Math.floor(Date.UTC(Number(y), Number(mo) - 1, Number(d),
                                   Number(h), Number(m), Number(s2)) / 1000);
    }
    function getmypid() { return J.pid(); }
    function ini_get(k) { var v = J.ini(String(k)); return v === undefined ? false : v; }
    function ini_set(k, v) {
        var old = J.ini(String(k));
        J.setIni(String(k), String(v));
        return old === undefined ? false : old;
    }
    function session_name(n) {
        var old = J.ini('jhp.session.name');
        if (n !== undefined) J.setIni('jhp.session.name', String(n));
        return old === undefined ? false : old;
    }
    function flock() { return false; }        /* advisory locks are not exposed */

    /* user constants: define() / defined() / constant() */
    var userConst = {};
    function define(name, value) { userConst[String(name)] = value; return true; }
    function defined(name) {
        var n = String(name);
        return Object.prototype.hasOwnProperty.call(userConst, n) || (n in G);
    }
    function constant(name) {
        var n = String(name);
        if (Object.prototype.hasOwnProperty.call(userConst, n)) return userConst[n];
        return (n in G) ? G[n] : null;
    }

    /* hooks used by the C side */
    G.__jhp_boot = boot;
    G.__jhp_shutdown = shutdown;
})();
