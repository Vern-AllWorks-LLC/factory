<?php
// Use Factory programs from PHP 7.4 or later.
//
//     $shop = new Program('shop.fact', ['price' => fn(array $a) => 25]);
//     $total = $shop->call('total', ['lines' => [['sku' => 'bolt', 'count' => 4]]]);   // ['Ok' => 100]
//
// It starts `factory`, from the PATH, the variable FACTORY, or the third
// argument. No extension is needed, but proc_open must be allowed.
// Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
declare(strict_types=1);

namespace VernAllWorks\Factory;

final class Program
{
    private const FLAGS = JSON_THROW_ON_ERROR | JSON_UNESCAPED_UNICODE | JSON_UNESCAPED_SLASHES | JSON_PRESERVE_ZERO_FRACTION;

    /** @var array JSON Schemas of the functions that can be called */
    public $schema = [];
    /** @var array<string, callable> */
    private $host;
    private $process;
    private $in;
    private $out;

    /**
     * @param array<string, callable> $host the foreign functions by name; each gets an array of the arguments, and what it throws becomes an Err
     */
    public function __construct(string $path, array $host = [], ?string $factory = null)
    {
        $this->host = $host;
        $factory = $factory ?? (getenv('FACTORY') ?: 'factory');
        // A list of arguments goes to the program as it is, without a shell.
        $process = @proc_open([$factory, 'serve', $path], [0 => ['pipe', 'r'], 1 => ['pipe', 'w']], $pipes);
        if (!is_resource($process)) {
            throw new FactoryException('ended', "cannot start `$factory`");
        }
        $this->process = $process;
        [$this->in, $this->out] = $pipes;
        [$kind, $text] = $this->receive();
        if ($kind !== 'ready') {
            $this->close();
            $errors = json_decode($text, true, 512, self::FLAGS);
            $messages = array_map(fn($e) => $e['code'] . ': ' . $e['message'], array_filter($errors, fn($e) => $e['severity'] === 'error'));
            throw new FactoryException('program_errors', implode('; ', $messages), $errors);
        }
        $this->schema = json_decode($text, true, 512, self::FLAGS);
    }

    public function __destruct()
    {
        $this->close();
    }

    /** End the program. */
    public function close(): void
    {
        if ($this->process !== null) {
            fclose($this->in);
            fclose($this->out);
            proc_close($this->process);
            $this->process = null;
        }
    }

    /** Call a function, and return its result. */
    public function call(string $function, array $arguments = [], array $options = [])
    {
        return $this->run($function, $arguments, $options)['result'];
    }

    /** Call a function, and return the whole answer: result, stdout, stderr, effects and steps. */
    public function run(string $function, array $arguments = [], array $options = []): array
    {
        if (!preg_match('/\A[a-z_][a-z0-9_]*\z/', $function)) {
            throw new \InvalidArgumentException("`$function` is not the name of a function");
        }
        // As objects, so that an empty array is {} and not [].
        $this->send('call', $function, json_encode((object) $arguments, self::FLAGS), json_encode((object) $options, self::FLAGS));
        while (true) {
            $line = $this->receive();
            if ($line[0] === 'result') {
                return json_decode($line[2], true, 512, self::FLAGS);
            }
            if ($line[0] === 'fault') {
                throw new FactoryException($line[1], json_decode($line[2], true, 512, self::FLAGS), json_decode($line[3], true, 512, self::FLAGS));
            }
            if ($line[0] === 'foreign') {
                $this->answer($line[1], $line[2]);
            }
        }
    }

    private function answer(string $name, string $arguments): void
    {
        try {
            if (!isset($this->host[$name])) {
                throw new \RuntimeException("the host has no function `$name`");
            }
            $reply = ['ok', json_encode(($this->host[$name])(json_decode($arguments, true, 512, self::FLAGS)), self::FLAGS)];
        } catch (\Throwable $e) {
            $reply = ['error', json_encode($e->getMessage(), self::FLAGS & ~JSON_THROW_ON_ERROR | JSON_INVALID_UTF8_SUBSTITUTE)];
        }
        $this->send(...$reply);
    }

    private function send(string ...$fields): void
    {
        if ($this->process === null || @fwrite($this->in, implode("\t", $fields) . "\n") === false) {
            throw new FactoryException('ended', 'factory ended');
        }
        fflush($this->in);
    }

    /** @return string[] at least two fields */
    private function receive(): array
    {
        $line = fgets($this->out);
        if ($line === false) {
            throw new FactoryException('ended', 'factory ended');
        }
        return array_pad(explode("\t", rtrim($line, "\r\n")), 2, '');
    }
}
