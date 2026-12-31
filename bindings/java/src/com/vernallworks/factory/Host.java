// Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
package com.vernallworks.factory;

/** Provides the foreign functions of a program. */
@FunctionalInterface
public interface Host {
    /**
     * Answer a call with JSON. An exception becomes an Err in the program.
     *
     * @param function the name of the foreign function
     * @param arguments a JSON object of its arguments
     */
    String call(String function, String arguments) throws Exception;
}
