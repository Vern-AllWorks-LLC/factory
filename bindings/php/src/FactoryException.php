<?php
// Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
declare(strict_types=1);

namespace VernAllWorks\Factory;

/** A fault, a call that was refused, or a program with errors. */
final class FactoryException extends \RuntimeException
{
    /** @var string such as "requires_failed" or "not_granted" */
    public $kind;
    /** @var mixed the whole answer, or the list of diagnostics */
    public $details;

    public function __construct(string $kind, string $message, $details = null)
    {
        parent::__construct("$kind: $message");
        $this->kind = $kind;
        $this->details = $details;
    }
}
