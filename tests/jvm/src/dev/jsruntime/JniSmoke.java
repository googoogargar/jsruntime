package dev.jsruntime;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;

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

        // Cryptography through JNI: Java providers, plus a CommonJS entry point.
        try (JsRuntime cryptoRuntime = new JsRuntime()) {
            try {
            Path cryptoMain = Files.createTempFile("jsrt-crypto-", ".js");
            String script = String.join("\n",
                    "const crypto = require('node:crypto');",
                    "const assert = require('node:assert');",
                    "const sha = crypto.createHash('sha256').update('abc').digest('hex');",
                    "assert.strictEqual(sha, 'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad');",
                    "const hmac = crypto.createHmac('sha256', 'key').update('data').digest('hex');",
                    "assert.strictEqual(hmac.length, 64);",
                    "assert.strictEqual(crypto.randomBytes(16).length, 16);",
                    "const derived = crypto.pbkdf2Sync('password', 'salt', 1, 32, 'sha256').toString('hex');",
                    "assert.strictEqual(derived, '120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b');",
                    "assert.strictEqual(crypto.timingSafeEqual(Buffer.from('abc'), Buffer.from('abc')), true);",
                    "assert.ok(crypto.getHashes().indexOf('sha256') !== -1);",
                    "const webcrypto = require('node:webcrypto');",
                    "webcrypto.subtle.digest('SHA-256', Buffer.from('abc')).then((buffer) => {",
                    "  assert.strictEqual(Buffer.from(buffer).toString('hex'), sha);",
                    "  globalThis.__cryptoDone = true;",
                    "});");
            Files.write(cryptoMain, script.getBytes(StandardCharsets.UTF_8));
            check(cryptoRuntime.runMain(cryptoMain.toString()) == 0,
                    "runMain executes a CommonJS entry point");
            check("true".equals(cryptoRuntime.eval("globalThis.__cryptoDone === true")),
                    "crypto async digest completed");
            Files.deleteIfExists(cryptoMain);
            } catch (IOException error) {
                check(false, "crypto test file: " + error.getMessage());
            }
        }

        // HTTP client through OkHttp: run an http server and call it back.
        try (JsRuntime httpRuntime = new JsRuntime()) {
            try {
                Path httpMain = Files.createTempFile("jsrt-http-client-", ".js");
                String clientScript = String.join("\n",
                        "const http = require('node:http');",
                        "const assert = require('node:assert');",
                        "const server = http.createServer((req, res) => {",
                        "  const chunks = [];",
                        "  req.on('data', (c) => chunks.push(c));",
                        "  req.on('end', () => {",
                        "    res.setHeader('X-Server', 'jsrt');",
                        "    res.end('reply:' + req.method + ':' + req.url + ':' + Buffer.concat(chunks).toString());",
                        "  });",
                        "});",
                        "server.listen(0, '127.0.0.1', () => {",
                        "  const port = server.address().port;",
                        "  http.get({ host: '127.0.0.1', port: port, path: '/get' }, (res) => {",
                        "    let body = '';",
                        "    res.on('data', (chunk) => { body += chunk.toString(); });",
                        "    res.on('end', () => {",
                        "      try {",
                        "        assert.strictEqual(res.statusCode, 200);",
                        "        assert.strictEqual(res.headers['x-server'], 'jsrt');",
                        "        assert.strictEqual(body, 'reply:GET:/get:');",
                        "        const req = http.request({ host: '127.0.0.1', port: port, path: '/post', method: 'POST' }, (post) => {",
                        "          let postBody = '';",
                        "          post.on('data', (chunk) => { postBody += chunk.toString(); });",
                        "          post.on('end', () => {",
                        "            try {",
                        "              assert.strictEqual(postBody, 'reply:POST:/post:payload');",
                        "              globalThis.__httpClientDone = true;",
                        "            } catch (error) { globalThis.__httpClientError = error.message; }",
                        "            server.close();",
                        "          });",
                        "        });",
                        "        req.on('error', (error) => { globalThis.__httpClientError = error.message; server.close(); });",
                        "        req.end('payload');",
                        "      } catch (error) { globalThis.__httpClientError = error.message; server.close(); }",
                        "    });",
                        "  }).on('error', (error) => { globalThis.__httpClientError = error.message; server.close(); });",
                        "});");
                Files.write(httpMain, clientScript.getBytes(StandardCharsets.UTF_8));
                check(httpRuntime.runMain(httpMain.toString()) == 0,
                        "http client entry point ran");
                check("true".equals(httpRuntime.eval("globalThis.__httpClientDone === true")),
                        "OkHttp client GET/POST round trip");
                check("undefined".equals(httpRuntime.eval("String(globalThis.__httpClientError)")),
                        "OkHttp client reported no error");
                Files.deleteIfExists(httpMain);
            } catch (IOException error) {
                check(false, "http client test file: " + error.getMessage());
            }
        }

        if (failures != 0) {
            System.err.println(failures + " check(s) failed");
            System.exit(1);
        }
        System.out.println("all JNI tests passed");
    }
}
