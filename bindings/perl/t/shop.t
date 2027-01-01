# Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
use strict;
use warnings;
use utf8;
use Test::More;
use Factory::Lang;

my $folder = '../../tests/embed';
my $shop = Factory::Lang->load("$folder/shop.fact");
is(Factory::Lang::version(), '0.5.1', 'version');
is($shop->call('divide', { a => 7, b => 2 }), 3, 'result');
ok(!eval { $shop->call('divide', { a => 7, b => 0 }); 1 }, 'a fault dies');
is($@->kind, 'requires_failed', 'and says why');
my $answer = $shop->run('greet', { name => 'é🙂' });
is($answer->{result}, 'HELLO é🙂!', 'text');
is($answer->{stdout}, "greeting é🙂\n", 'output');
$shop->host(price => sub { $_[0]{sku} eq 'bolt' ? 25 : die "no such item é\n" });
is_deeply($shop->call('total', { lines => [{ sku => 'bolt', count => 4 }] }), { Ok => 100 }, 'host');
is_deeply($shop->call('total', { lines => [{ sku => 'x', count => 4 }] }), { Err => 'no such item é' }, 'host error');
is_deeply($shop->call('total_at_once', { lines => [({ sku => 'bolt', count => 1 }) x 9] }), [({ Ok => 25 }) x 9], 'host from tasks');
like($shop->call('read', { path => 'money.fact' }, { allow_read => $folder })->{Ok}, qr/shout/, 'options');
is(Factory::Lang->load_text('import a from "a.fact"; fn f() -> Int { return a.one(); }', modules => { 'a.fact' => 'fn one() -> Int { return 1; }' })->call('f'), 1, 'modules');
ok(!eval { Factory::Lang->load_text('fn f() -> Int { return x; }'); 1 }, 'errors die');
like("$@", qr/UNKNOWN_NAME/, 'and are listed');
done_testing();
