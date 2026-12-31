// Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
package com.vernallworks.factory;

import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.util.Locale;
import java.util.concurrent.locks.ReadWriteLock;
import java.util.concurrent.locks.ReentrantReadWriteLock;

/**
 * A Factory program. Arguments, options and results are JSON text.
 *
 * <pre>{@code
 * try (Program shop = Program.load("shop.fact")) {
 *     shop.setHost((function, arguments) -> "25");
 *     String cents = shop.call("total", "{\"lines\": []}");
 * }
 * }</pre>
 *
 * It can be used from several threads.
 */
public final class Program implements AutoCloseable {
    static {
        loadLibrary();
    }

    private final ReadWriteLock lock = new ReentrantReadWriteLock();
    private long handle;
    private volatile Host host;

    private Program(long handle) {
        this.handle = handle;
        if (!ok(handle)) {
            String diagnostics = text(diagnostics(handle));
            unload(handle);
            this.handle = 0;
            throw new FactoryException("the program has errors: " + diagnostics, diagnostics);
        }
    }

    /** Load a program from a file. */
    public static Program load(String path) {
        return new Program(loadFile(bytes(path)));
    }

    /** Load from text. {@code modules} is a JSON object from import paths to texts. */
    public static Program fromText(String name, String text, String modules) {
        return new Program(loadText(bytes(name), bytes(text), bytes(modules)));
    }

    /** Provide the foreign functions of the program; null takes them away. */
    public void setHost(Host host) {
        this.host = host;
    }

    public String call(String function, String arguments) {
        return call(function, arguments, "{}");
    }

    /** The result as JSON. Throws on a fault. */
    public String call(String function, String arguments, String options) {
        String answer = callRaw(function, arguments, options);
        String good = "{\"ok\":true,\"result\":";
        if (!answer.startsWith(good)) {
            throw new FactoryException("`" + function + "` failed: " + answer, answer);
        }
        // Text inside the result has its quotes escaped, so this can only be the end of it.
        return answer.substring(good.length(), answer.indexOf(",\"stdout\":\"", good.length()));
    }

    /** The whole answer: also output, steps, and faults. */
    public String callRaw(String function, String arguments, String options) {
        lock.readLock().lock();
        try {
            return text(call(open(), bytes(function), bytes(arguments), bytes(options), host));
        } finally {
            lock.readLock().unlock();
        }
    }

    /** JSON Schemas of the functions that can be called. */
    public String schema() {
        lock.readLock().lock();
        try {
            return text(schema(open()));
        } finally {
            lock.readLock().unlock();
        }
    }

    @Override
    public void close() {
        lock.writeLock().lock();
        try {
            if (handle != 0) {
                unload(handle);
            }
            handle = 0;
        } finally {
            lock.writeLock().unlock();
        }
    }

    public static String version() {
        return text(nativeVersion());
    }

    private long open() {
        if (handle == 0) {
            throw new IllegalStateException("the program is closed");
        }
        return handle;
    }

    private static byte[] bytes(String s) {
        if (s.indexOf('\0') >= 0) {
            throw new IllegalArgumentException("the text contains U+0000");
        }
        return s.getBytes(StandardCharsets.UTF_8);
    }

    private static String text(byte[] b) {
        return new String(b, StandardCharsets.UTF_8);
    }

    /** Called from native code. Returns the answer, or throws. */
    private static byte[] answer(Host host, byte[] function, byte[] arguments) throws Exception {
        String r = host.call(text(function), text(arguments));
        return bytes(r == null ? "null" : r);
    }

    /** Called from native code. */
    private static byte[] describe(Throwable t) {
        String m = t.getMessage();
        return (m == null ? t.toString() : m).replace('\0', ' ').getBytes(StandardCharsets.UTF_8);
    }

    private static void loadLibrary() {
        String path = System.getProperty("factory.library");
        if (path != null) {
            System.load(path);
            return;
        }
        String os = System.getProperty("os.name").toLowerCase(Locale.ROOT);
        String arch = System.getProperty("os.arch").toLowerCase(Locale.ROOT);
        arch = arch.equals("amd64") || arch.equals("x86_64") ? "x86_64" : arch.equals("aarch64") || arch.equals("arm64") ? "arm64" : arch;
        os = os.contains("win") ? "windows" : os.contains("mac") ? "macos" : "linux";
        String name = System.mapLibraryName("factory_jni");
        try (InputStream in = Program.class.getResourceAsStream("/natives/" + os + "-" + arch + "/" + name)) {
            if (in == null) { // Android packages it, and others may have installed it
                System.loadLibrary("factory_jni");
                return;
            }
            Path file = Files.createTempFile("factory", name);
            file.toFile().deleteOnExit();
            Files.copy(in, file, StandardCopyOption.REPLACE_EXISTING);
            System.load(file.toString());
        } catch (IOException e) {
            throw new UnsatisfiedLinkError("cannot unpack " + name + ": " + e);
        }
    }

    private static native byte[] nativeVersion();
    private static native long loadFile(byte[] path);
    private static native long loadText(byte[] name, byte[] text, byte[] modules);
    private static native void unload(long handle);
    private static native boolean ok(long handle);
    private static native byte[] diagnostics(long handle);
    private static native byte[] schema(long handle);
    private static native byte[] call(long handle, byte[] function, byte[] arguments, byte[] options, Host host);
}
