// Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
package com.vernallworks.factory;

/** A program has errors, a function faulted, or a call was refused. */
public class FactoryException extends RuntimeException {
    private static final long serialVersionUID = 1;
    private final String details;

    FactoryException(String message, String details) {
        super(message);
        this.details = details;
    }

    /** The whole answer, or the diagnostics of a program, as JSON. */
    public String details() {
        return details;
    }
}
