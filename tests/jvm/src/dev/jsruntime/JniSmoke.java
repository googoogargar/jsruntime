package dev.jsruntime;

/**
 * Host-side JNI smoke test: creates a runtime through the Java API, evaluates
 * scripts, runs the event loop and checks error propagation.
 */
public final class JniSmoke {
    private static int failures;

    private static void check(boolean condition, String what) {
        if (condition) {
            System.out.println("ok - " + what);
        } else {
            System.out.println("not ok - " + what);
            failures++;
        }
    }

    public static void main(String[] args) {
        check("0.1.0".equals(JsRuntime.version()), "native version matches the library version");

        try (JsRuntime runtime = new JsRuntime()) {
            check("3".equals(runtime.eval("1 + 2")), "eval arithmetic");

            // Astral plane characters must survive the JNI string conversion.
            check("2".equals(runtime.eval("'\uD83D\uDE00'.length")), "eval astral length");
            check("\uD83D\uDE00".equals(runtime.eval("'\uD83D\uDE00'")), "eval astral round trip");

            runtime.eval("globalThis.order = [];"
                    + "globalThis.mark = (s) => order.push(s);"
                    + "Promise.resolve().then(() => mark('microtask'));"
                    + "queueMicrotask(() => mark('queueMicrotask'));");
            runtime.run();
            check("microtask,queueMicrotask".equals(runtime.eval("order.join(',')")),
                    "microtasks ran while the loop drained");

            // Exceptions thrown by scripts become Java exceptions.
            try {
                runtime.eval("throw new Error('boom')", "boom.js");
                check(false, "eval exception surfaced");
            } catch (RuntimeException error) {
                check(error.getMessage() != null && error.getMessage().contains("boom"),
                        "eval exception message contains the JS error");
            }

            // The runtime keeps working after a script error.
            check("42".equals(runtime.eval("40 + 2")), "runtime usable after an exception");

            // Unhandled rejections abort the loop and are reported.
            runtime.eval("Promise.reject(new Error('rejected'));");
            try {
                runtime.run();
                check(false, "unhandled rejection surfaced");
            } catch (RuntimeException error) {
                check(error.getMessage() != null && error.getMessage().contains("rejected"),
                        "unhandled rejection message");
            }

            check("7".equals(runtime.eval("3 + 4")), "runtime usable after a rejection");

            check(runtime.run() == 0, "run() returns the default exit code");

            runtime.eval("process.exit(3);");
            check(runtime.run() == 3, "run() returns the process exit code");
        }

        if (failures != 0) {
            System.err.println(failures + " check(s) failed");
            System.exit(1);
        }
        System.out.println("all JNI tests passed");
    }
}
