<?php
/*
 * gen_conformance.php - record the PHP answer for every case in
 * tests/conformance/cases.txt into tests/conformance/expected.txt.
 *
 *   php tools/gen_conformance.php [cases.txt] [expected.txt]
 *
 * The result is a two-column, tab separated file:  <name>\t<json value>
 * An expression that throws is recorded as  __ERR__  (JHP error messages are
 * not comparable across engines, so only "it errored" is meaningful).
 *
 * expected.txt is checked in, so the CI job does not need a PHP binary; re-run
 * this script by hand whenever cases.txt grows.
 */
declare(strict_types=1);

/* Pinned to a named zone both engines know.  This image ships Etc/UTC as a
 * copy of Asia/Shanghai, so asking the oracle for "UTC" returns +08:00. */
date_default_timezone_set('Asia/Shanghai');
error_reporting(E_ALL);
ini_set('display_errors', 'stderr');

/* Cases such as sort(A(3, 1, 2)) hand a literal to a by-reference parameter:
 * PHP still returns the right value, it just grumbles.  Only values matter
 * here, so swallow notices/warnings (a real failure throws instead). */
set_error_handler(static function () { return true; });

/* helpers shared with tests/conformance/run.jhp */
function A(): array { return func_get_args(); }
function M(): array {
    $args = func_get_args();
    $out  = [];
    for ($i = 0; $i + 1 < count($args); $i += 2) {
        $out[$args[$i]] = $args[$i + 1];
    }
    return $out;
}
function sum_pair($carry, $item) { return $carry + $item; }

function norm($v): string {
    if (is_float($v) && is_nan($v))  { return '"__NAN__"'; }
    if (is_float($v) && is_infinite($v)) { return $v > 0 ? '"__INF__"' : '"__-INF__"'; }
    $j = json_encode($v, JSON_UNESCAPED_UNICODE | JSON_UNESCAPED_SLASHES | JSON_PARTIAL_OUTPUT_ON_ERROR);
    if ($j === false || $j === null) { return '"__UNENCODABLE__"'; }
    return $j;
}

$root   = dirname(__DIR__);
$cases  = $argv[1] ?? $root . '/tests/conformance/cases.txt';
$expect = $argv[2] ?? $root . '/tests/conformance/expected.txt';

$lines = file($cases, FILE_IGNORE_NEW_LINES);
if ($lines === false) { fwrite(STDERR, "cannot read $cases\n"); exit(1); }

$out = [];
$seen = [];
$n = 0;
foreach ($lines as $no => $line) {
    if ($line === '' || $line[0] === '#') { continue; }
    $parts = explode("\t", $line, 2);
    if (count($parts) !== 2) {
        fwrite(STDERR, "cases.txt:" . ($no + 1) . ": expected name<TAB>expression\n");
        exit(1);
    }
    [$name, $expr] = $parts;
    if (isset($seen[$name])) { fwrite(STDERR, "duplicate case name: $name\n"); exit(1); }
    $seen[$name] = true;
    try {
        $v = eval('return (' . $expr . ');');
        $value = norm($v);
    } catch (Throwable $e) {
        $value = '"__ERR__"';
    }
    $out[] = $name . "\t" . $value;
    $n++;
}

if (file_put_contents($expect, implode("\n", $out) . "\n") === false) {
    fwrite(STDERR, "cannot write $expect\n");
    exit(1);
}
echo "wrote $expect: $n cases (PHP " . PHP_VERSION . ")\n";
