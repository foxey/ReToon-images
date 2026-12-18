// SPDX-License-Identifier: GPL-2.0-or-later
// The address matching of the Security page (app.js: ipNum, inRange, rangesOf):
// "is your address in the list" decides the lock-out warning.
const fs = require('fs'), assert = require('assert');
const src = fs.readFileSync(__dirname + '/../web/app.js', 'utf8');
const a = src.indexOf('/* An address as [number, bits]');
const b = src.indexOf("const fw = $('#f-fw');");
const { ipNum, inRange, rangesOf } = new Function(src.slice(a, b) + '\nreturn { ipNum, inRange, rangesOf };')();
const yes = (ip, r) => assert(inRange(ip, r), `${ip} should be in ${r}`);
const no = (ip, r) => assert(!inRange(ip, r), `${ip} should not be in ${r}`);
yes('192.168.178.7', '192.168.178.0/24'); no('192.168.179.7', '192.168.178.0/24');
yes('10.0.15.255', '10.0.0.0/20'); no('10.0.16.0', '10.0.0.0/20');
yes('1.2.3.4', '1.2.3.4'); no('1.2.3.5', '1.2.3.4'); yes('9.9.9.9', '0.0.0.0/0');
yes('fe80::1234', 'fe80::/10'); no('fd00::1', 'fe80::/10'); yes('fd12:3456:789a::5', 'fd12:3456:789a::/48');
no('fd12:3456:789b::5', 'fd12:3456:789a::/48'); yes('2001:db8::1', '2001:db8::1/128'); yes('::1', '::1');
yes('::ffff:192.168.178.7', '192.168.178.0/24');			// IPv4 seen through an IPv6 socket
no('192.168.178.7', 'fe80::/10'); no('fe80::1', '192.168.178.0/24');	// families do not mix
for (const bad of ['1.2.3', '1.2.3.256', 'abc', '1::2::3', '12345::1', '1.2.3.4.5', ':::', '']) assert.strictEqual(ipNum(bad), null, bad);
no('1.2.3.4', '1.2.3.0/33'); no('1.2.3.4', 'x/24');
assert.deepStrictEqual(rangesOf('10.0.0.0/20, 192.168.178.0/24;fd00::/8  1.2.3.4'), ['10.0.0.0/20', '192.168.178.0/24', 'fd00::/8', '1.2.3.4']);
assert.deepStrictEqual(rangesOf(''), []);
console.log('ok: IPv4 and IPv6 ranges, mapped addresses, bad input, lists');
