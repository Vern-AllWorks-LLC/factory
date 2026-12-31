<?php
// Usage: FACTORY=path/to/factory php bindings/php/test.php
// Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
declare(strict_types=1);

require __DIR__ . '/src/FactoryException.php';
require __DIR__ . '/src/Program.php';

use VernAllWorks\Factory\FactoryException;
use VernAllWorks\Factory\Program;

function expect(string $what, $got, $want): void
{
    if ($got !== $want) {
        echo "FAIL php $what: ", json_encode($got), ', wanted ', json_encode($want), "\n";
        exit(1);
    }
}

function kind(callable $f): string
{
    try {
        $f();
        return 'none';
    } catch (FactoryException $e) {
        return $e->kind;
    }
}

$folder = dirname(__DIR__, 2) . '/tests/embed';
$shop = new Program("$folder/shop.fact", ['price' => function (array $a) {
    if ($a['sku'] !== 'bolt') {
        throw new RuntimeException("no such item\t🙂\n");
    }
    return 25;
}]);
$total = fn(string $sku, int $count) => $shop->call('total', ['lines' => [['sku' => $sku, 'count' => $count]]]);
expect('result', $shop->call('divide', ['a' => 7, 'b' => 2]), 3);
expect('fault', kind(fn() => $shop->call('divide', ['a' => 7, 'b' => 0])), 'requires_failed');
expect('refused', kind(fn() => $shop->call('read', ['path' => 'money.fact'])), 'not_granted');
expect('no arguments', $shop->call('lines'), [null, null, null]);
expect('host', $total('bolt', 4), ['Ok' => 100]);
expect('host error', $total('x', 4), ['Err' => "no such item\t🙂\n"]);
$answer = $shop->run('greet', ['name' => 'é🙂']);
expect('text', [$answer['result'], $answer['stdout']], ['HELLO é🙂!', "greeting é🙂\n"]);
expect('options', strpos($shop->call('read', ['path' => 'money.fact'], ['allow_read' => $folder])['Ok'], 'shout') !== false, true);
expect('schema', in_array('divide', array_column($shop->schema, 'name'), true), true);
$shop->close();
expect('closed', kind(fn() => $shop->call('divide', ['a' => 1, 'b' => 1])), 'ended');
expect('errors', kind(fn() => new Program("$folder/api_test.c")), 'program_errors');
echo "php: all passed\n";
