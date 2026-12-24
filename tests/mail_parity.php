<?php
// PHP twin of tests/cases/mail_parity.jhp, used by tools/mail_smoke.py.
//
// PHP on Linux hands the message to sendmail_path; the harness points that at a
// shell shim which copies stdin to a file and exits 0, so what we print here is
// exactly the byte stream PHP would have sent.  JHP produces the same stream
// through the file transport, and the two are compared line by line.
$out = getenv('JHP_PHP_MAIL_OUT');
if (!$out) {
    fwrite(STDERR, "JHP_PHP_MAIL_OUT must be set\n");
    exit(2);
}
$to      = 'Bob <bob@example.test>, carol@example.test';
$subject = 'jhp_mail 对拍';
$body    = "line one\n.line two\nEND";
$headers = "From: JHP Test <jhp@example.test>\n" .
           "Cc: dave@example.test\n" .
           "Bcc: erin@example.test\n" .
           "X-JHP-Test: parity";

$ok = mail($to, $subject, $body, $headers);
if (!$ok || !is_file($out)) {
    fwrite(STDERR, "mail() failed\n");
    exit(1);
}
$msg = file_get_contents($out);
// PHP writes "\n" line endings; normalise the way the harness does
$msg = str_replace("\r\n", "\n", $msg);
echo $msg;
