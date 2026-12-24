<?php
// PHP twin of tests/cases/mysqli_parity.jhp: both print the same report so
// tools/mysqli_smoke.py can diff them line by line.  Kept deliberately dull --
// no var_export/json_encode, just one canonical spelling per value.
mysqli_report(MYSQLI_REPORT_OFF);
function s($v) {
    if ($v === null) return "NULL";
    if ($v === true) return "true";
    if ($v === false) return "false";
    return (string)$v;
}
$host = getenv('JHP_MYSQL_HOST') ?: '127.0.0.1';
$port = (int)(getenv('JHP_MYSQL_PORT') ?: 3306);
$user = getenv('JHP_MYSQL_USER') ?: 'jhp';
$pass = getenv('JHP_MYSQL_PASS') ?: 'jhppass';
$db   = getenv('JHP_MYSQL_DB') ?: 'jhptest';

$bad = @mysqli_connect($host, $user, 'nope', $db, $port);
echo "bad:", s($bad), " errno:", mysqli_connect_errno() > 0 ? 'y' : 'n',
     " msg:", strlen(mysqli_connect_error()) > 0 ? 'y' : 'n', "\n";

$c = mysqli_connect($host, $user, $pass, $db, $port);
echo "conn:", $c instanceof mysqli ? 'y' : 'n', "\n";
echo "charset:", s(mysqli_set_charset($c, 'utf8mb4')), " ping:", s(mysqli_ping($c)), "\n";
mysqli_query($c, 'DROP TABLE IF EXISTS p');
mysqli_query($c, 'CREATE TABLE p (id INT AUTO_INCREMENT PRIMARY KEY, '
                 . 'name VARCHAR(64) NOT NULL, note TEXT NULL) ENGINE=InnoDB '
                 . 'DEFAULT CHARSET=utf8mb4');
echo "ins:", s(mysqli_query($c, "INSERT INTO p (name,note) VALUES ('alpha','first')")),
     " aff:", mysqli_affected_rows($c), " id:", mysqli_insert_id($c), "\n";

$risky = "O'Reilly \\ \"quoted\" \ttab";
$esc = mysqli_real_escape_string($c, $risky);
echo "esc:", $esc, "\n";
mysqli_query($c, "INSERT INTO p (name,note) VALUES ('" . $esc . "',NULL)");
echo "id2:", mysqli_insert_id($c), "\n";
mysqli_query($c, "INSERT INTO p (name) VALUES ('中文编码 ✓')");
echo "aff2:", mysqli_affected_rows($c), "\n";

$r = mysqli_query($c, 'SELECT id,name,note FROM p ORDER BY id');
echo "rows:", mysqli_num_rows($r), " cols:", mysqli_num_fields($r), "\n";
while (($row = mysqli_fetch_assoc($r)) !== null) {
    echo "row:", s($row['id']), "|", s($row['name']), "|", s($row['note']), "\n";
}
echo "past:", s(mysqli_fetch_assoc($r)), "\n";
echo "seek:", s(mysqli_data_seek($r, 0)), "\n";
$o = mysqli_fetch_object($r);
echo "obj:", s($o->id), "|", s($o->name), "|", s($o->note), "\n";
$both = mysqli_fetch_assoc(mysqli_query($c, 'SELECT id FROM p ORDER BY id LIMIT 1'));
$b2 = mysqli_fetch_array(mysqli_query($c, 'SELECT id FROM p ORDER BY id LIMIT 1'), MYSQLI_BOTH);
echo "both:", s($both['id']), "|", s($b2[0]), "|", s($b2['id']), "\n";
echo "rowmode:", s(mysqli_fetch_row(mysqli_query($c, 'SELECT id,name FROM p ORDER BY id LIMIT 1'))[1]), "\n";

echo "badq:", s(mysqli_query($c, 'SELECT * FROM nope')),
     " errno:", mysqli_errno($c), " msg:", strlen(mysqli_error($c)) > 0 ? 'y' : 'n', "\n";
echo "autocommit:", s(mysqli_autocommit($c, false)), "\n";
mysqli_query($c, "INSERT INTO p (name) VALUES ('rolled')");
echo "rollback:", s(mysqli_rollback($c)), "\n";
$n = mysqli_fetch_assoc(mysqli_query($c, 'SELECT COUNT(*) AS n FROM p'));
echo "after_rb:", s($n['n']), "\n";
mysqli_query($c, "INSERT INTO p (name) VALUES ('kept')");
echo "commit:", s(mysqli_commit($c)), "\n";
echo "autocommit_on:", s(mysqli_autocommit($c, true)), "\n";
$n = mysqli_fetch_assoc(mysqli_query($c, 'SELECT COUNT(*) AS n FROM p'));
echo "after_cm:", s($n['n']), "\n";

$e = mysqli_query($c, 'SELECT id FROM p WHERE id < 0');
echo "empty:", mysqli_num_rows($e), "|", mysqli_num_fields($e), "|", s(mysqli_fetch_assoc($e)), "\n";
echo "free:", s(mysqli_free_result($e)), "\n";
echo "info:", strlen(mysqli_get_server_info($c)) > 0 ? 'y' : 'n',
     " host:", strlen(mysqli_get_host_info($c)) > 0 ? 'y' : 'n', "\n";
mysqli_query($c, 'DROP TABLE p');
echo "close:", s(mysqli_close($c)), "\n";
