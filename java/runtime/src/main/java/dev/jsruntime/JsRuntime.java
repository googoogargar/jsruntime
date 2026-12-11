package dev.jsruntime;

/**
 * Java entry point for the JSRuntime native library.
 *
 * <p>All methods must be used from the thread that created the instance: that
 * thread is the JavaScript event loop thread while {@link #run()} executes.
 * An instance is not thread safe.</p>
 */
public final class JsRuntime implements AutoCloseable {
    static {
        System.loadLibrary("jsruntime");
    }

    private long handle;

    public JsRuntime() {
        handle = nativeCreate();
        if (handle == 0) {
            throw new IllegalStateException("cannot create the JavaScript runtime");
        }
    }

    /** Evaluates a classic script in the global scope; returns its completion value. */
    public String eval(String source) {
        return eval(source, "<eval>");
    }

    /**
     * Evaluates a classic script in the global scope.
     *
     * @param source    JavaScript source code
     * @param filename  name used in stack traces
     * @return the completion value converted to a string
     * @throws RuntimeException when the script throws
     */
    public String eval(String source, String filename) {
        ensureOpen();
        return nativeEval(handle, source, filename);
    }

    /**
     * Runs the event loop until it has no more work.
     *
     * @return the process exit code (0 unless process.exit() was called)
     * @throws RuntimeException on uncaught exceptions or unhandled rejections
     */
    public int run() {
        ensureOpen();
        return nativeRun(handle);
    }

    /**
     * Loads a CommonJS main module and runs the event loop.
     *
     * @param path absolute or relative path to the entry module
     * @return the process exit code (0 unless process.exit() was called)
     * @throws RuntimeException on load errors, uncaught exceptions or
     *         unhandled rejections
     */
    public int runMain(String path) {
        ensureOpen();
        return nativeRunMain(handle, path);
    }

    /**
     * Loads a bootstrap script in the builtin-transform phase and drains the
     * loop. During this phase the script may call
     * {@code __transformBuiltin(name, callback)} to wrap builtin modules or to
     * install module-resolution hooks; the registrations persist for later
     * runs of this runtime.
     *
     * @param path absolute or relative path to the transform script
     * @return the process exit code
     * @throws RuntimeException on load errors, uncaught exceptions or
     *         unhandled rejections
     */
    public int runTransformMain(String path) {
        ensureOpen();
        return nativeRunTransformMain(handle, path);
    }

    /** Version of the runtime library, e.g. {@code 0.1.0}. */
    public static String version() {
        return nativeVersion();
    }

    @Override
    public void close() {
        if (handle != 0) {
            nativeDestroy(handle);
            handle = 0;
        }
    }

    private void ensureOpen() {
        if (handle == 0) {
            throw new IllegalStateException("JSRuntime instance is closed");
        }
    }

    // --- native methods ----------------------------------------------------

    private static native long nativeCreate();

    private static native void nativeDestroy(long handle);

    private static native String nativeEval(long handle, String source, String filename);

    private static native int nativeRun(long handle);

    private static native int nativeRunMain(long handle, String path);

    private static native int nativeRunTransformMain(long handle, String path);

    private static native String nativeVersion();
}
