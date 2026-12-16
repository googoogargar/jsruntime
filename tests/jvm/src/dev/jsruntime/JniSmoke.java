package dev.jsruntime;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.ServerSocket;
import java.net.Socket;
import java.net.InetAddress;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.security.KeyFactory;
import java.security.KeyStore;
import java.security.PrivateKey;
import java.security.cert.Certificate;
import java.security.cert.CertificateFactory;
import java.security.cert.X509Certificate;
import java.security.spec.PKCS8EncodedKeySpec;
import java.util.Base64;
import javax.net.ssl.KeyManagerFactory;
import javax.net.ssl.SSLContext;
import javax.net.ssl.SSLServerSocket;
import javax.net.ssl.SSLSocket;

/**
 * Host-side JNI smoke test: creates a runtime through the Java API, evaluates
 * scripts, runs the event loop and checks error propagation.
 */
public final class JniSmoke {
    private static int failures;

    private static SSLContext tlsServerContext() throws Exception {
        String directory = System.getProperty("jsrt.test.certs");
        CertificateFactory factory = CertificateFactory.getInstance("X.509");
        X509Certificate certificate;
        try (InputStream input = Files.newInputStream(Paths.get(directory, "cert.pem"))) {
            certificate = (X509Certificate) factory.generateCertificate(input);
        }
        String pem = new String(Files.readAllBytes(Paths.get(directory, "key.pem")),
                StandardCharsets.UTF_8);
        StringBuilder body = new StringBuilder();
        for (String line : pem.split("\\R")) {
            if (line.startsWith("-----")) {
                continue;
            }
            body.append(line.trim());
        }
        PrivateKey key = KeyFactory.getInstance("RSA")
                .generatePrivate(new PKCS8EncodedKeySpec(Base64.getDecoder().decode(body.toString())));
        KeyStore store = KeyStore.getInstance("PKCS12");
        store.load(null, null);
        store.setKeyEntry("server", key, "changeit".toCharArray(),
                new Certificate[] { certificate });
        KeyManagerFactory managers = KeyManagerFactory
                .getInstance(KeyManagerFactory.getDefaultAlgorithm());
        managers.init(store, "changeit".toCharArray());
        SSLContext context = SSLContext.getInstance("TLS");
        context.init(managers.getKeyManagers(), null, null);
        return context;
    }

    private static String JavaString(String value) {
        return "\"" + value.replace("\\", "\\\\").replace("\"", "\\\"") + "\"";
    }


    /** Minimal RFC6455 server: one handshake, one text frame, echo of the client frame. */
    private static int startWebSocketServer() throws IOException {
        final ServerSocket server = new ServerSocket(0, 1, InetAddress.getLoopbackAddress());
        Thread thread = new Thread(new Runnable() {
            @Override
            public void run() {
                try (Socket socket = server.accept()) {
                    InputStream in = socket.getInputStream();
                    StringBuilder request = new StringBuilder();
                    int value;
                    while (!request.toString().contains("\r\n\r\n") &&
                           (value = in.read()) != -1) {
                        request.append((char) value);
                    }
                    String key = "";
                    for (String line : request.toString().split("\r\n")) {
                        if (line.toLowerCase().startsWith("sec-websocket-key:")) {
                            key = line.substring(line.indexOf(':') + 1).trim();
                        }
                    }
                    String accept = Base64.getEncoder().encodeToString(
                            java.security.MessageDigest.getInstance("SHA-1").digest(
                                    (key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11")
                                            .getBytes(StandardCharsets.UTF_8)));
                    OutputStream out = socket.getOutputStream();
                    out.write(("HTTP/1.1 101 Switching Protocols\r\n"
                            + "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                            + "Sec-WebSocket-Accept: " + accept + "\r\n\r\n")
                            .getBytes(StandardCharsets.US_ASCII));
                    byte[] payload = "hello".getBytes(StandardCharsets.UTF_8);
                    out.write(new byte[] { (byte) 0x81, (byte) payload.length });
                    out.write(payload);
                    out.write(new byte[] { (byte) 0x82, 0x02, 0x01, 0x02 });
                    out.flush();
                    byte[] header = new byte[2];
                    in.read(header, 0, 2);
                    int length = header[1] & 0x7f;
                    byte[] mask = new byte[4];
                    in.read(mask, 0, 4);
                    byte[] body = new byte[length];
                    in.read(body, 0, length);
                    for (int i = 0; i < body.length; i++) {
                        body[i] ^= mask[i % 4];
                    }
                    if (!new String(body, StandardCharsets.UTF_8).equals("ping")) {
                        System.err.println("unexpected WebSocket frame from script");
                    }
                    out.write(new byte[] { (byte) 0x88, 0x02, 0x03, (byte) 0xE8 });
                    out.flush();
                } catch (Exception error) {
                    /* The runtime closes the socket after the test. */
                }
            }
        });
        thread.setDaemon(true);
        thread.start();
        return server.getLocalPort();
    }


    private static int startSseServer() throws IOException {
        final ServerSocket server = new ServerSocket(0, 1, InetAddress.getLoopbackAddress());
        Thread thread = new Thread(new Runnable() {
            @Override
            public void run() {
                try (Socket socket = server.accept()) {
                    InputStream in = socket.getInputStream();
                    StringBuilder request = new StringBuilder();
                    int value;
                    while (!request.toString().contains("\r\n\r\n") &&
                           (value = in.read()) != -1) {
                        request.append((char) value);
                    }
                    OutputStream out = socket.getOutputStream();
                    out.write(("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n"
                            + "Cache-Control: no-cache\r\nConnection: keep-alive\r\n\r\n"
                            + "data: first\n\n"
                            + "event: custom\ndata: {\"a\":1}\n\n")
                            .getBytes(StandardCharsets.UTF_8));
                    out.flush();
                    Thread.sleep(300);
                } catch (Exception error) {
                    /* The runtime closes the stream after the test. */
                }
            }
        });
        thread.setDaemon(true);
        thread.start();
        return server.getLocalPort();
    }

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

        // Builtin transform phase: __transformBuiltin registrations persist into
        // the following main run.
        try (JsRuntime transformRuntime = new JsRuntime()) {
            try {
                Path directory = Files.createTempDirectory("jsrt-transform-");
                Path transformPath = directory.resolve("transform.js");
                Path mainPath = directory.resolve("main.js");
                Path hookedPath = directory.resolve("hooked-target.js");
                Files.write(hookedPath, "module.exports = { hooked: true };".getBytes(StandardCharsets.UTF_8));
                Files.write(transformPath, String.join("\n",
                        "__transformBuiltin('node:path', (exports) => {",
                        "  exports.injected = () => 'yes';",
                        "  return exports;",
                        "});",
                        "const Module = require('module');",
                        "const originalLoad = Module._load;",
                        "Module._load = function (request, parent, isMain) {",
                        "  if (request === '@hooked-load') return { loadedHook: true };",
                        "  return originalLoad.apply(this, arguments);",
                        "};",
                        "const originalResolve = Module._resolveFilename;",
                        "Module._resolveFilename = function (request, parent) {",
                        "  if (request === '@hooked-target') return " + JavaString(hookedPath.toString()) + ";",
                        "  return originalResolve.apply(this, arguments);",
                        "};",
                        "__transformBuiltin('*', (specifier, parent) => {",
                        "  globalThis.__hookParents = globalThis.__hookParents || [];",
                        "  globalThis.__hookParents.push(String(parent));",
                        "  return specifier === '@virtual-path' ? 'node:path' : undefined;",
                        "});",
                        "__transformBuiltin('*', (specifier, parent) => {",
                        "  if (specifier.indexOf('./') === 0) return 'file://' + require('path').join(require('path').dirname(String(parent)), specifier);",
                        "  return specifier === '@virtual-source' ? {",
                        "    filename: 'virtual-source.js',",
                        "    source: 'module.exports = { value: 7 };',",
                        "  } : undefined;",
                        "});").getBytes(StandardCharsets.UTF_8));
                Files.write(mainPath, String.join("\n",
                        "const assert = require('node:assert');",
                        "const path = require('node:path');",
                        "(async () => {",
                        "assert.strictEqual(path.injected(), 'yes');",
                        "const virtual = require('@virtual-path');",
                        "assert.strictEqual(virtual.basename('/a/b'), 'b');",
                        "const virtualSource = require('@virtual-source');",
                        "assert.strictEqual(virtualSource.value, 7);",
                        "const hooked = require('@hooked-target');",
                        "assert.strictEqual(hooked.hooked, true);",
                        "const hookedLoad = require('@hooked-load');",
                        "assert.strictEqual(hookedLoad.loadedHook, true);",
                        "assert.strictEqual(require('node:path').basename('/x/y'), 'y');",
                        "const created = require('module').createRequire(__filename);",
                        "assert.strictEqual(created('./hooked-target.js').hooked, true);",
                        "const createdAbsolute = created(require('node:path').join(__dirname, 'hooked-target.js'));",
                        "assert.strictEqual(createdAbsolute.hooked, true);",
                        "const absoluteMain = require('node:path').join(__dirname, 'main.js');",
                        "const selfNs = await import(absoluteMain);",
                        "const fileMain = await import('file://' + absoluteMain);",
                        "assert.strictEqual(typeof selfNs, 'object');",
                        "assert.strictEqual(typeof fileMain, 'object');",
                        "assert.ok(globalThis.__hookParents.some((p) => p.indexOf('main.js') !== -1 && p.indexOf('<') === -1));",
                        "const dynamicImport = new Function('s', 'return import(s)');",
                        "const dynamicNs = await dynamicImport('./hooked-target.js');",
                        "assert.strictEqual(dynamicNs.hooked, true);",
                        "globalThis.__transformMainOk = true;",
                        "})();").getBytes(StandardCharsets.UTF_8));
                check(transformRuntime.runTransformMain(transformPath.toString()) == 0,
                        "transform phase entry point ran");
                check(transformRuntime.runMain(mainPath.toString()) == 0,
                        "main entry point ran after transform phase");
                check("true".equals(transformRuntime.eval("globalThis.__transformMainOk === true")),
                        "builtin transform and resolver hook applied");
                Files.deleteIfExists(transformPath);
                Files.deleteIfExists(mainPath);
                Files.deleteIfExists(hookedPath);
                Files.deleteIfExists(directory);
            } catch (IOException error) {
                check(false, "transform phase test files: " + error.getMessage());
            }
        }

        // node:buffer module statics.
        try (JsRuntime bufferModuleRuntime = new JsRuntime()) {
            try {
                Path bufferMain = Files.createTempFile("jsrt-buffer-module-", ".js");
                Files.write(bufferMain, String.join("\n",
                        "const assert = require('node:assert');",
                        "const bufferModule = require('node:buffer');",
                        "assert.strictEqual(bufferModule.constants, bufferModule.Buffer.constants);",
                        "assert.ok(bufferModule.kMaxLength > 0);",
                        "assert.strictEqual(typeof bufferModule.copyBytesFrom, 'function');",
                        "globalThis.__bufferModuleDone = true;"
                ).getBytes(StandardCharsets.UTF_8));
                check(bufferModuleRuntime.runMain(bufferMain.toString()) == 0,
                        "buffer module entry point ran");
                check("true".equals(bufferModuleRuntime.eval("globalThis.__bufferModuleDone === true")),
                        "node:buffer exports constants/kMaxLength/copyBytesFrom");
                Files.deleteIfExists(bufferMain);
            } catch (IOException error) {
                check(false, "buffer module test file: " + error.getMessage());
            }
        }



        // Global EventSource over OkHttp.
        try (JsRuntime sseRuntime = new JsRuntime()) {
            try {
                int ssePort = startSseServer();
                Path sseMain = Files.createTempFile("jsrt-eventsource-", ".js");
                Files.write(sseMain, String.join("\n",
                        "const assert = require('node:assert');",
                        "assert.strictEqual(typeof EventSource, 'function');",
                        "const source = new EventSource('http://127.0.0.1:" + ssePort + "/events');",
                        "assert.strictEqual(source.readyState, EventSource.CONNECTING);",
                        "source.onopen = () => { assert.strictEqual(source.readyState, EventSource.OPEN); };",
                        "source.onmessage = (event) => { assert.strictEqual(event.data, 'first'); };",
                        "source.addEventListener('custom', (event) => {",
                        "  assert.strictEqual(event.data.a, 1);",
                        "  globalThis.__sseDone = true;",
                        "  source.close();",
                        "});",
                        "source.onerror = () => { globalThis.__sseError = true; };"
                ).getBytes(StandardCharsets.UTF_8));
                check(sseRuntime.runMain(sseMain.toString()) == 0,
                        "EventSource entry point ran");
                check("true".equals(sseRuntime.eval("globalThis.__sseDone === true")),
                        "EventSource open/message/custom event");
                check("undefined".equals(sseRuntime.eval("String(globalThis.__sseError)")),
                        "EventSource reported no error");
                Files.deleteIfExists(sseMain);
            } catch (IOException error) {
                check(false, "EventSource test file: " + error.getMessage());
            }
        }

        // child_process local IPC channel (epoll-based, no thread-pool wait).
        try (JsRuntime ipcRuntime = new JsRuntime()) {
            try {
                Path ipcMain = Files.createTempFile("jsrt-ipc-", ".js");
                Files.write(ipcMain, String.join("\n",
                        "const assert = require('node:assert');",
                        "const cp = require('node:child_process');",
                        "const forkedChild = cp.fork('/bin/echo', { execPath: '/bin/echo', stdio: ['pipe', 'pipe', 'pipe', 'ipc'] });",
                        "assert.strictEqual(forkedChild.connected, true);",
                        "forkedChild.disconnect();",
                        "const child = cp.spawn('/bin/echo', ['x'], { ipc: true });",
                        "assert.strictEqual(child.connected, true);",
                        "let received = null;",
                        "child.on('message', (message) => {",
                        "  received = message;",
                        "  child.disconnect();",
                        "  globalThis.__ipcDone = true;",
                        "});",
                        "child.send({ hello: 'world' });",
                        "setTimeout(() => { if (!globalThis.__ipcDone) { globalThis.__ipcError = 'timeout'; } child.kill(); }, 100);"
                ).getBytes(StandardCharsets.UTF_8));
                check(ipcRuntime.runMain(ipcMain.toString()) == 0,
                        "child_process IPC entry point ran");
                check("true".equals(ipcRuntime.eval("globalThis.__ipcDone === true")),
                        "child_process IPC send/message/disconnect");
                check("undefined".equals(ipcRuntime.eval("String(globalThis.__ipcError)")),
                        "child_process IPC reported no error");
                Files.deleteIfExists(ipcMain);
            } catch (IOException error) {
                check(false, "child_process IPC test file: " + error.getMessage());
            }
        }

        // Global WebSocket over OkHttp.
        try (JsRuntime wsRuntime = new JsRuntime()) {
            try {
                int wsPort = startWebSocketServer();
                Path wsMain = Files.createTempFile("jsrt-websocket-", ".js");
                Files.write(wsMain, String.join("\n",
                        "const assert = require('node:assert');",
                        "assert.strictEqual(typeof WebSocket, 'function');",
                        "const socket = new WebSocket('ws://127.0.0.1:" + wsPort + "/socket');",
                        "assert.strictEqual(socket.readyState, WebSocket.CONNECTING);",
                        "socket.binaryType = 'arraybuffer';",
                        "assert.strictEqual(socket.binaryType, 'arraybuffer');",
                        "socket.onopen = () => { assert.strictEqual(socket.readyState, WebSocket.OPEN); };",
                        "socket.onmessage = (event) => {",
                        "  if (typeof event.data === 'string') {",
                        "    assert.strictEqual(event.data, 'hello');",
                        "    socket.send('ping');",
                        "  } else {",
                        "    assert.ok(event.data instanceof ArrayBuffer);",
                        "  }",
                        "  socket.close();",
                        "  globalThis.__wsDone = true;",
                        "};",
                        "socket.onerror = (event) => { globalThis.__wsError = event.message; };"
                ).getBytes(StandardCharsets.UTF_8));
                check(wsRuntime.runMain(wsMain.toString()) == 0,
                        "WebSocket entry point ran");
                check("true".equals(wsRuntime.eval("globalThis.__wsDone === true")),
                        "WebSocket open/message/send round trip");
                check("undefined".equals(wsRuntime.eval("String(globalThis.__wsError)")),
                        "WebSocket reported no error");
                Files.deleteIfExists(wsMain);
            } catch (IOException error) {
                check(false, "WebSocket test file: " + error.getMessage());
            }
        }

        // data: URL dynamic ESM imports.
        try (JsRuntime dataRuntime = new JsRuntime()) {
            try {
                Path dataMain = Files.createTempFile("jsrt-data-import-", ".js");
                String dataScript = String.join("\n",
                        "(async () => {",
                        "const assert = require('node:assert');",
                        "const ns = await import('data:text/javascript,export default 42');",
                        "assert.strictEqual(ns.default, 42);",
                        "const encoded = Buffer.from('export const answer = 7;').toString('base64');",
                        "const ns2 = await import('data:text/javascript;base64,' + encoded);",
                        "assert.strictEqual(ns2.answer, 7);",
                        "globalThis.__dataImportDone = true;",
                        "})().catch((error) => { globalThis.__dataImportError = String(error && error.message); });");
                Files.write(dataMain, dataScript.getBytes(StandardCharsets.UTF_8));
                check(dataRuntime.runMain(dataMain.toString()) == 0,
                        "data: import entry point ran");
                check("true".equals(dataRuntime.eval("globalThis.__dataImportDone === true")),
                        "data: URL dynamic import (plain and base64)");
                check("undefined".equals(dataRuntime.eval("String(globalThis.__dataImportError)")),
                        "data: import reported no error");
                Files.deleteIfExists(dataMain);
            } catch (IOException error) {
                check(false, "data: import test file: " + error.getMessage());
            }
        }

        // AsyncLocalStorage propagation without an explicit async_hooks hook.
        try (JsRuntime alsRuntime = new JsRuntime()) {
            try {
                Path alsMain = Files.createTempFile("jsrt-als-", ".js");
                String alsScript = String.join("\n",
                        "(async () => {",
                        "const assert = require('node:assert');",
                        "const fs = require('node:fs');",
                        "const { AsyncLocalStorage } = require('node:async_hooks');",
                        "const storage = new AsyncLocalStorage();",
                        "const seen = [];",
                        "await storage.run({ id: 'r1' }, async () => {",
                        "  seen.push(storage.getStore() && storage.getStore().id);",
                        "  await new Promise((resolve) => setTimeout(resolve, 1));",
                        "  seen.push(storage.getStore() && storage.getStore().id);",
                        "  await new Promise((resolve) => setImmediate(resolve));",
                        "  seen.push(storage.getStore() && storage.getStore().id);",
                        "  await fs.promises.readFile(__filename, 'utf8');",
                        "  seen.push(storage.getStore() && storage.getStore().id);",
                        "});",
                        "seen.push(storage.getStore() === undefined ? null : storage.getStore());",
                        "assert.deepStrictEqual(seen, ['r1', 'r1', 'r1', 'r1', null]);",
                        "globalThis.__alsDone = true;",
                        "})().catch((error) => { globalThis.__alsError = String(error && error.message); });");
                Files.write(alsMain, alsScript.getBytes(StandardCharsets.UTF_8));
                check(alsRuntime.runMain(alsMain.toString()) == 0,
                        "AsyncLocalStorage entry point ran");
                check("true".equals(alsRuntime.eval("globalThis.__alsDone === true")),
                        "AsyncLocalStorage survives await/setTimeout/setImmediate/fs");
                check("undefined".equals(alsRuntime.eval("String(globalThis.__alsError)")),
                        "AsyncLocalStorage reported no error");
                Files.deleteIfExists(alsMain);
            } catch (IOException error) {
                check(false, "AsyncLocalStorage test file: " + error.getMessage());
            }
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
                    "const aesKey = Buffer.from('2b7e151628aed2a6abf7158809cf4f3c', 'hex');",
                    "const aesIv = Buffer.from('000102030405060708090a0b0c0d0e0f', 'hex');",
                    "const plaintext = Buffer.from('6bc1bee22e409f96e93d7e117393172a', 'hex');",
                    "const cipher = crypto.createCipheriv('aes-128-cbc', aesKey, aesIv);",
                    "const ciphertext = Buffer.concat([cipher.update(plaintext), cipher.final()]);",
                    "assert.ok(ciphertext.length > plaintext.length);",
                    "const decipher = crypto.createDecipheriv('aes-128-cbc', aesKey, aesIv);",
                    "assert.ok(Buffer.concat([decipher.update(ciphertext), decipher.final()]).equals(plaintext));",
                    "const gcmKey = Buffer.alloc(16, 7);",
                    "const gcmIv = Buffer.alloc(12, 3);",
                    "const gcmData = Buffer.from('aes-gcm payload');",
                    "const aad = Buffer.from('header');",
                    "const gcmCipher = crypto.createCipheriv('aes-128-gcm', gcmKey, gcmIv);",
                    "gcmCipher.setAAD(aad);",
                    "const gcmCiphertext = Buffer.concat([gcmCipher.update(gcmData), gcmCipher.final()]);",
                    "const authTag = gcmCipher.getAuthTag();",
                    "assert.strictEqual(authTag.length, 16);",
                    "const gcmDecipher = crypto.createDecipheriv('aes-128-gcm', gcmKey, gcmIv);",
                    "gcmDecipher.setAAD(aad);",
                    "gcmDecipher.setAuthTag(authTag);",
                    "assert.ok(Buffer.concat([gcmDecipher.update(gcmCiphertext), gcmDecipher.final()]).equals(gcmData));",
                    "const pair = crypto.generateKeyPairSync('rsa', { modulusLength: 2048 });",
                    "const signature = crypto.sign('sha256', Buffer.from('signed data'), pair.privateKey);",
                    "assert.strictEqual(crypto.verify('sha256', Buffer.from('signed data'), pair.publicKey, signature), true);",
                    "assert.strictEqual(crypto.verify('sha256', Buffer.from('tampered'), pair.publicKey, signature), false);",
                    "assert.ok(crypto.getCiphers().indexOf('aes-256-gcm') !== -1);",
                    "const secretKeyObject = crypto.createSecretKey(Buffer.alloc(16, 4));",
                    "assert.ok(Buffer.isBuffer(secretKeyObject.export()) && secretKeyObject.export().length === 16);",
                    "assert.strictEqual(crypto.createHmac('sha256', secretKeyObject).update('x').digest('hex').length, 64);",
                    "const keyPairObject = crypto.generateKeyPairSync('rsa', { modulusLength: 2048 });",
                    "assert.strictEqual(keyPairObject.publicKey.type, 'public');",
                    "assert.strictEqual(keyPairObject.privateKey.type, 'private');",
                    "assert.ok(keyPairObject.publicKey.export().indexOf('BEGIN PUBLIC KEY') !== -1);",
                    "let invalidKeyThrew = false;",
                    "try { crypto.createPrivateKey('standalone-jwt-secret'); } catch (error) { invalidKeyThrew = error.code === 'ERR_CRYPTO_INVALID_KEY'; }",
                    "assert.strictEqual(invalidKeyThrew, true);",
                    "const privateKeyObject = crypto.createPrivateKey(keyPairObject.privateKey);",
                    "const publicKeyObject = crypto.createPublicKey(keyPairObject.publicKey);",
                    "const objectSignature = crypto.sign('sha256', Buffer.from('key object'), privateKeyObject);",
                    "assert.strictEqual(crypto.verify('sha256', Buffer.from('key object'), publicKeyObject, objectSignature), true);",
                    "assert.ok(privateKeyObject.export().indexOf('BEGIN PRIVATE KEY') !== -1);",
                    "const objectCipher = crypto.createCipheriv('aes-128-cbc', crypto.createSecretKey(Buffer.alloc(16, 7)), Buffer.alloc(16, 1));",
                    "const objectCiphertext = Buffer.concat([objectCipher.update(Buffer.from('key object cipher')), objectCipher.final()]);",
                    "const objectDecipher = crypto.createDecipheriv('aes-128-cbc', crypto.createSecretKey(Buffer.alloc(16, 7)), Buffer.alloc(16, 1));",
                    "assert.strictEqual(Buffer.concat([objectDecipher.update(objectCiphertext), objectDecipher.final()]).toString(), 'key object cipher');",
                    "const webcrypto = require('node:webcrypto');",
                    "(async () => {",
                    "  const digest = await webcrypto.subtle.digest('SHA-256', Buffer.from('abc'));",
                    "  assert.strictEqual(Buffer.from(digest).toString('hex'), sha);",
                    "  const filledBuffer = Buffer.alloc(8);",
                    "  crypto.randomFillSync(filledBuffer);",
                    "  assert.strictEqual(filledBuffer.length, 8);",
                    "  const asyncFilled = await new Promise((resolve, reject) => {",
                    "    crypto.randomFill(Buffer.alloc(4), (error, buffer) => error ? reject(error) : resolve(buffer.length));",
                    "  });",
                    "  assert.strictEqual(asyncFilled, 4);",
                    "  const randomValue = crypto.randomInt(1, 10);",
                    "  assert.ok(randomValue >= 1 && randomValue < 10);",
                    "  const asyncRandom = await new Promise((resolve, reject) => {",
                    "    crypto.randomInt(5, (error, value) => error ? reject(error) : resolve(value));",
                    "  });",
                    "  assert.ok(asyncRandom >= 0 && asyncRandom < 5);",
                    "  assert.ok(/^[0-9a-f-]{36}$/.test(crypto.randomUUID()));",
                    "  const generatedAes = crypto.generateKeySync('aes', { length: 128 });",
                    "  assert.strictEqual(generatedAes.type, 'secret');",
                    "  assert.strictEqual(generatedAes.export().length, 16);",
                    "  const hkdfOutput = crypto.hkdfSync('sha256', Buffer.alloc(22, 0x0b), Buffer.from('000102030405060708090a0b0c', 'hex'), Buffer.from('f0f1f2f3f4f5f6f7f8f9', 'hex'), 42);",
                    "  assert.strictEqual(hkdfOutput.toString('hex'), '3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865');",
                    "  const hkdfAsync = await new Promise((resolve, reject) => {",
                    "    crypto.hkdf('sha256', Buffer.alloc(22, 0x0b), Buffer.from('000102030405060708090a0b0c', 'hex'), Buffer.from('f0f1f2f3f4f5f6f7f8f9', 'hex'), 42, (error, output) => error ? reject(error) : resolve(output));",
                    "  });",
                    "  assert.ok(hkdfAsync.equals(hkdfOutput));",
                    "  const generatedHmac = await new Promise((resolve, reject) => {",
                    "    crypto.generateKey('hmac', { length: 256 }, (error, key) => error ? reject(error) : resolve(key));",
                    "  });",
                    "  assert.strictEqual(generatedHmac.export().length, 32);",
                    "  const aesKey = await webcrypto.subtle.generateKey({ name: 'AES-GCM', length: 256 }, true, ['encrypt', 'decrypt']);",
                    "  const iv = crypto.randomBytes(12);",
                    "  const plaintext = Buffer.from('webcrypto aes-gcm payload');",
                    "  const sealed = await webcrypto.subtle.encrypt({ name: 'AES-GCM', iv: iv }, aesKey, plaintext);",
                    "  const opened = await webcrypto.subtle.decrypt({ name: 'AES-GCM', iv: iv }, aesKey, sealed);",
                    "  assert.ok(Buffer.from(opened).equals(plaintext));",
                    "  const rawKey = Buffer.from(await webcrypto.subtle.exportKey('raw', aesKey));",
                    "  assert.strictEqual(rawKey.length, 32);",
                    "  const jwk = await webcrypto.subtle.exportKey('jwk', aesKey);",
                    "  assert.strictEqual(jwk.kty, 'oct');",
                    "  const jwkImported = await webcrypto.subtle.importKey('jwk', jwk, { name: 'AES-GCM' }, true, ['encrypt', 'decrypt']);",
                    "  const jwkIv = crypto.randomBytes(12);",
                    "  const jwkSealed = await webcrypto.subtle.encrypt({ name: 'AES-GCM', iv: jwkIv }, jwkImported, Buffer.from('jwk payload'));",
                    "  assert.ok(Buffer.from(await webcrypto.subtle.decrypt({ name: 'AES-GCM', iv: jwkIv }, jwkImported, jwkSealed)).equals(Buffer.from('jwk payload')));",
                    "  const keyToWrap = await webcrypto.subtle.generateKey({ name: 'AES-GCM', length: 128 }, true, ['encrypt', 'decrypt']);",
                    "  const wrappingKey = await webcrypto.subtle.generateKey({ name: 'AES-GCM', length: 256 }, true, ['wrapKey', 'unwrapKey']);",
                    "  const wrapIv = crypto.randomBytes(12);",
                    "  const wrappedKey = await webcrypto.subtle.wrapKey('raw', keyToWrap, wrappingKey, { name: 'AES-GCM', iv: wrapIv });",
                    "  const unwrappedKey = await webcrypto.subtle.unwrapKey('raw', wrappedKey, wrappingKey, { name: 'AES-GCM', iv: wrapIv }, { name: 'AES-GCM' }, true, ['encrypt', 'decrypt']);",
                    "  const unwrapIv = crypto.randomBytes(12);",
                    "  const unwrappedCiphertext = await webcrypto.subtle.encrypt({ name: 'AES-GCM', iv: unwrapIv }, unwrappedKey, Buffer.from('wrapped key'));",
                    "  assert.ok(Buffer.from(await webcrypto.subtle.decrypt({ name: 'AES-GCM', iv: unwrapIv }, keyToWrap, unwrappedCiphertext)).equals(Buffer.from('wrapped key')));",
                    "  const hmacKey = await webcrypto.subtle.importKey('raw', Buffer.from('secret'), { name: 'HMAC', hash: { name: 'SHA-256' } }, true, ['sign', 'verify']);",
                    "  const hmacSignature = await webcrypto.subtle.sign({ name: 'HMAC' }, hmacKey, Buffer.from('data'));",
                    "  assert.strictEqual(await webcrypto.subtle.verify({ name: 'HMAC' }, hmacKey, hmacSignature, Buffer.from('data')), true);",
                    "  const rsaPair = await webcrypto.subtle.generateKey({ name: 'RSASSA-PKCS1-v1_5', modulusLength: 2048, publicExponent: new Uint8Array([1, 0, 1]), hash: { name: 'SHA-256' } }, true, ['sign', 'verify']);",
                    "  const rsaSignature = await webcrypto.subtle.sign({ name: 'RSASSA-PKCS1-v1_5' }, rsaPair.privateKey, Buffer.from('signed'));",
                    "  assert.strictEqual(await webcrypto.subtle.verify({ name: 'RSASSA-PKCS1-v1_5' }, rsaPair.publicKey, rsaSignature, Buffer.from('signed')), true);",
                    "  const spki = await webcrypto.subtle.exportKey('spki', rsaPair.publicKey);",
                    "  assert.ok(spki.byteLength > 100);",
                    "  const oaepPair = crypto.generateKeyPairSync('rsa', { modulusLength: 2048 });",
                    "  const oaepCiphertext = crypto.publicEncrypt(oaepPair.publicKey, Buffer.from('oaep payload'));",
                    "  assert.ok(Buffer.from(crypto.privateDecrypt(oaepPair.privateKey, oaepCiphertext)).equals(Buffer.from('oaep payload')));",
                    "  const oaepWeb = await webcrypto.subtle.generateKey({ name: 'RSA-OAEP', modulusLength: 2048, publicExponent: new Uint8Array([1, 0, 1]), hash: { name: 'SHA-256' } }, true, ['encrypt', 'decrypt']);",
                    "  const oaepSealed = await webcrypto.subtle.encrypt({ name: 'RSA-OAEP' }, oaepWeb.publicKey, Buffer.from('web oaep'));",
                    "  assert.ok(Buffer.from(await webcrypto.subtle.decrypt({ name: 'RSA-OAEP' }, oaepWeb.privateKey, oaepSealed)).equals(Buffer.from('web oaep')));",
                    "  assert.ok(crypto.webcrypto.subtle !== undefined);",
                    "  assert.strictEqual(typeof globalThis.crypto, 'object');",
                    "  assert.ok(globalThis.crypto.subtle !== undefined);",
                    "  const ctrKeyBytes = crypto.randomBytes(32);",
                    "  const ctrIv = crypto.randomBytes(16);",
                    "  const ctrCipher = crypto.createCipheriv('aes-256-ctr', ctrKeyBytes, ctrIv);",
                    "  const ctrCiphertext = Buffer.concat([ctrCipher.update(Buffer.from('ctr data')), ctrCipher.final()]);",
                    "  const ctrDecipher = crypto.createDecipheriv('aes-256-ctr', ctrKeyBytes, ctrIv);",
                    "  assert.strictEqual(Buffer.concat([ctrDecipher.update(ctrCiphertext), ctrDecipher.final()]).toString(), 'ctr data');",
                    "  const cbcKey = await webcrypto.subtle.generateKey({ name: 'AES-CBC', length: 256 }, true, ['encrypt', 'decrypt']);",
                    "  const cbcIv = crypto.randomBytes(16);",
                    "  const cbcSealed = await webcrypto.subtle.encrypt({ name: 'AES-CBC', iv: cbcIv }, cbcKey, Buffer.from('cbc data'));",
                    "  assert.ok(Buffer.from(await webcrypto.subtle.decrypt({ name: 'AES-CBC', iv: cbcIv }, cbcKey, cbcSealed)).equals(Buffer.from('cbc data')));",
                    "  const ctrWebKey = await webcrypto.subtle.generateKey({ name: 'AES-CTR', length: 256 }, true, ['encrypt', 'decrypt']);",
                    "  const ctrSealed = await webcrypto.subtle.encrypt({ name: 'AES-CTR', counter: crypto.randomBytes(16), length: 64 }, ctrWebKey, Buffer.from('web ctr'));",
                    "  assert.ok(ctrSealed.byteLength > 0);",
                    "  assert.strictEqual(typeof crypto.getRandomValues, 'function');",
                    "  assert.strictEqual(crypto.getRandomValues(new Uint8Array(4)).length, 4);",
                    "  assert.ok(crypto.getCurves().includes('prime256v1'));",
                    "  assert.ok(crypto.getHashes().includes('sha256'));",
                    "  assert.ok(crypto.getCiphers().includes('aes-256-gcm'));",
                    "  assert.strictEqual(crypto.getFips(), 0);",
                    "  let fipsError = null;",
                    "  try { crypto.setFips(true); } catch (error) { fipsError = error; }",
                    "  assert.ok(fipsError !== null && fipsError.code === 'ERR_CRYPTO_FIPS_UNAVAILABLE');",
                    "  const secretJwk = { kty: 'oct', k: Buffer.from('secret-data').toString('base64url') };",
                    "  const secretFromJwk = crypto.createSecretKey({ format: 'jwk', key: secretJwk });",
                    "  assert.ok(secretFromJwk.export().equals(Buffer.from('secret-data')));",
                    "  assert.strictEqual(crypto.hash('sha256', 'abc', 'hex'), 'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad');",
                    "  const oneShotHmac = crypto.hmac('sha256', 'key', 'data', 'hex');",
                    "  assert.strictEqual(oneShotHmac, crypto.createHmac('sha256', 'key').update('data').digest('hex'));",
                    "  const kwKey = await webcrypto.subtle.generateKey({ name: 'AES-KW', length: 256 }, true, ['wrapKey', 'unwrapKey']);",
                    "  const kwSecret = await webcrypto.subtle.generateKey({ name: 'AES-GCM', length: 128 }, true, ['encrypt', 'decrypt']);",
                    "  const kwWrapped = await webcrypto.subtle.wrapKey('raw', kwSecret, kwKey, { name: 'AES-KW' });",
                    "  const kwUnwrapped = await webcrypto.subtle.unwrapKey('raw', kwWrapped, kwKey, { name: 'AES-KW' }, { name: 'AES-GCM' }, true, ['encrypt', 'decrypt']);",
                    "  const kwIv = crypto.randomBytes(12);",
                    "  const kwCiphertext = await webcrypto.subtle.encrypt({ name: 'AES-GCM', iv: kwIv }, kwUnwrapped, Buffer.from('kw secret'));",
                    "  assert.ok(Buffer.from(await webcrypto.subtle.decrypt({ name: 'AES-GCM', iv: kwIv }, kwSecret, kwCiphertext)).equals(Buffer.from('kw secret')));",
                    "  const promiseTimers = require('node:timers/promises');",
                    "  assert.strictEqual(await promiseTimers.setTimeout(1, 'timer-ok'), 'timer-ok');",
                    "  const timerAbort = new AbortController();",
                    "  timerAbort.abort();",
                    "  let timerAbortError = null;",
                    "  try { await promiseTimers.setTimeout(10, null, { signal: timerAbort.signal }); } catch (error) { timerAbortError = error; }",
                    "  assert.strictEqual(timerAbortError.name, 'AbortError');",
                    "  const generatedPrime = crypto.generatePrimeSync(64);",
                    "  assert.ok(generatedPrime.byteLength > 0);",
                    "  assert.strictEqual(crypto.checkPrimeSync(generatedPrime), true);",
                    "  const asyncPrime = await new Promise((resolve, reject) => {",
                    "    crypto.generatePrime(64, (error, prime) => error ? reject(error) : resolve(prime));",
                    "  });",
                    "  assert.strictEqual(crypto.checkPrimeSync(asyncPrime), true);",
                    "  assert.strictEqual(crypto.checkPrimeSync(Buffer.from([0])), false);",
                    "  const asyncPair = await new Promise((resolve, reject) => {",
                    "    crypto.generateKeyPair('rsa', { modulusLength: 2048 }, (error, publicKey, privateKey) => {",
                    "      if (error) { reject(error); } else { resolve({ publicKey, privateKey }); }",
                    "    });",
                    "  });",
                    "  const asyncSignature = crypto.sign('sha256', Buffer.from('async key'), asyncPair.privateKey);",
                    "  assert.strictEqual(crypto.verify('sha256', Buffer.from('async key'), asyncPair.publicKey, asyncSignature), true);",
                    "  const signer = crypto.createSign('sha256');",
                    "  signer.update('part1');",
                    "  signer.update('part2');",
                    "  let privateJwk;",
                    "  const streamSignature = signer.sign(asyncPair.privateKey, 'hex');",
                    "  const verifier = crypto.createVerify('sha256');",
                    "  verifier.update('part1');",
                    "  verifier.update('part2');",
                    "  assert.strictEqual(verifier.verify(asyncPair.publicKey, streamSignature, 'hex'), true);",
                    "  const alice = crypto.createECDH('P-256');",
                    "  alice.generateKeys();",
                    "  const bob = crypto.createECDH('P-256');",
                    "  bob.generateKeys();",
                    "  const aliceSecret = alice.computeSecret(bob.getPublicKey());",
                    "  const bobSecret = bob.computeSecret(alice.getPublicKey());",
                    "  assert.ok(aliceSecret.length > 0 && aliceSecret.equals(bobSecret));",
                    "  assert.strictEqual(alice.getPrivateKey().length, 32);",
                    "  const bobCopy = crypto.createECDH('P-256');",
                    "  bobCopy.setPrivateKey(alice.getPrivateKey());",
                    "  assert.strictEqual(bobCopy.getPublicKey('hex'), alice.getPublicKey('hex'));",
                    "  assert.ok(bobCopy.computeSecret(alice.getPublicKey()).equals(alice.computeSecret(bobCopy.getPublicKey())));",
                    "  const ecPair = crypto.generateKeyPairSync('ec', { namedCurve: 'P-256' });",
                    "  privateJwk = ecPair.privateKey.export({ format: 'jwk' });",
                    "  const publicJwk = ecPair.publicKey.export({ format: 'jwk' });",
                    "  assert.strictEqual(privateJwk.kty, 'EC');",
                    "  assert.ok(typeof privateJwk.d === 'string' && privateJwk.d.length > 0);",
                    "  assert.strictEqual(publicJwk.d, undefined);",
                    "  assert.strictEqual(privateJwk.x, publicJwk.x);",
                    "  const recreatedPrivate = crypto.createPrivateKey({ key: privateJwk, format: 'jwk' });",
                    "  const recreatedPublic = crypto.createPublicKey({ key: publicJwk, format: 'jwk' });",
                    "  const jwkSignature = crypto.sign('sha256', Buffer.from('jwk roundtrip'), recreatedPrivate);",
                    "  assert.strictEqual(crypto.verify('sha256', Buffer.from('jwk roundtrip'), recreatedPublic, jwkSignature), true);",
                    "  const publicDer = ecPair.publicKey.export({ format: 'der', type: 'spki' });",
                    "  const privateDer = ecPair.privateKey.export({ format: 'der', type: 'pkcs8' });",
                    "  assert.ok(Buffer.isBuffer(publicDer) && publicDer.length > 0);",
                    "  assert.ok(Buffer.isBuffer(privateDer) && privateDer.length > 0);",
                    "  const ecSignature = crypto.sign('sha256', Buffer.from('ec data'), ecPair.privateKey);",
                    "  assert.strictEqual(crypto.verify('sha256', Buffer.from('ec data'), ecPair.publicKey, ecSignature), true);",
                    "  const oaepLabelPair = await webcrypto.subtle.generateKey({ name: 'RSA-OAEP', modulusLength: 2048, hash: 'SHA-256' }, true, ['encrypt', 'decrypt']);",
                    "  const oaepLabel = Buffer.from('oaep-label');",
                    "  const oaepLabelCiphertext = await webcrypto.subtle.encrypt({ name: 'RSA-OAEP', label: oaepLabel }, oaepLabelPair.publicKey, Buffer.from('oaep data'));",
                    "  assert.ok(Buffer.from(await webcrypto.subtle.decrypt({ name: 'RSA-OAEP', label: oaepLabel }, oaepLabelPair.privateKey, oaepLabelCiphertext)).equals(Buffer.from('oaep data')));",
                    "  const pssPair = await webcrypto.subtle.generateKey({ name: 'RSA-PSS', modulusLength: 2048, hash: 'SHA-256' }, true, ['sign', 'verify']);",
                    "  const pssSignature = await webcrypto.subtle.sign({ name: 'RSA-PSS', saltLength: 32 }, pssPair.privateKey, Buffer.from('pss data'));",
                    "  assert.ok(pssSignature.byteLength > 0);",
                    "  assert.strictEqual(await webcrypto.subtle.verify({ name: 'RSA-PSS', saltLength: 32 }, pssPair.publicKey, pssSignature, Buffer.from('pss data')), true);",
                    "  assert.strictEqual(await webcrypto.subtle.verify({ name: 'RSA-PSS', saltLength: 32 }, pssPair.publicKey, pssSignature, Buffer.from('other')), false);",
                    "  const aliceEcdh = await webcrypto.subtle.generateKey({ name: 'ECDH', namedCurve: 'P-256' }, true, ['deriveBits', 'deriveKey']);",
                    "  const bobEcdh = await webcrypto.subtle.generateKey({ name: 'ECDH', namedCurve: 'P-256' }, true, ['deriveBits', 'deriveKey']);",
                    "  const aliceWebSecret = await webcrypto.subtle.deriveBits({ name: 'ECDH', public: bobEcdh.publicKey }, aliceEcdh.privateKey, 256);",
                    "  const bobWebSecret = await webcrypto.subtle.deriveBits({ name: 'ECDH', public: aliceEcdh.publicKey }, bobEcdh.privateKey, 256);",
                    "  assert.ok(aliceWebSecret.byteLength === 32 && Buffer.from(aliceWebSecret).equals(Buffer.from(bobWebSecret)));",
                    "  const aliceEcdhAes = await webcrypto.subtle.deriveKey({ name: 'ECDH', public: bobEcdh.publicKey }, aliceEcdh.privateKey, { name: 'AES-GCM', length: 256 }, true, ['encrypt', 'decrypt']);",
                    "  const ecdhIv = crypto.randomBytes(12);",
                    "  const ecdhCiphertext = await webcrypto.subtle.encrypt({ name: 'AES-GCM', iv: ecdhIv }, aliceEcdhAes, Buffer.from('ecdh key'));",
                    "  assert.ok(Buffer.from(await webcrypto.subtle.decrypt({ name: 'AES-GCM', iv: ecdhIv }, aliceEcdhAes, ecdhCiphertext)).equals(Buffer.from('ecdh key')));",
                    "  const aliceEcdhRaw = await webcrypto.subtle.exportKey('raw', aliceEcdh.publicKey);",
                    "  assert.ok(aliceEcdhRaw.byteLength === 65 && new Uint8Array(aliceEcdhRaw)[0] === 4);",
                    "  const ecWeb = await webcrypto.subtle.generateKey({ name: 'ECDSA', namedCurve: 'P-256' }, true, ['sign', 'verify']);",
                    "  const ecWebSignature = await webcrypto.subtle.sign({ name: 'ECDSA', hash: { name: 'SHA-256' } }, ecWeb.privateKey, Buffer.from('ec web'));",
                    "  assert.strictEqual(ecWebSignature.byteLength, 64);",
                    "  const kwVector = crypto.aesKeyWrap(Buffer.from('000102030405060708090a0b0c0d0e0f', 'hex'), Buffer.from('00112233445566778899aabbccddeeff', 'hex'), true);",
                    "  assert.strictEqual(kwVector.toString('hex'), '1fa68b0a8112b447aef34bd8fb5a7b829d3e862371d2cfe5');",
                    "  for (const curve of ['P-384', 'P-521']) {",
                    "    const pair = await webcrypto.subtle.generateKey({ name: 'ECDSA', namedCurve: curve }, true, ['sign', 'verify']);",
                    "    const signature = await webcrypto.subtle.sign({ name: 'ECDSA', hash: { name: 'SHA-384' } }, pair.privateKey, Buffer.from(curve));",
                    "    assert.strictEqual(signature.byteLength, curve === 'P-384' ? 96 : 132);",
                    "    assert.strictEqual(await webcrypto.subtle.verify({ name: 'ECDSA', hash: { name: 'SHA-384' } }, pair.publicKey, signature, Buffer.from(curve)), true);",
                    "  }",
                    "  assert.strictEqual(await webcrypto.subtle.verify({ name: 'ECDSA', hash: { name: 'SHA-256' } }, ecWeb.publicKey, ecWebSignature, Buffer.from('ec web')), true);",
                    "  const rsaJwkPublic = await webcrypto.subtle.exportKey('jwk', rsaPair.publicKey);",
                    "  const rsaJwkPrivate = await webcrypto.subtle.exportKey('jwk', rsaPair.privateKey);",
                    "  assert.strictEqual(rsaJwkPublic.kty, 'RSA');",
                    "  const rsaJwkPrivateImported = await webcrypto.subtle.importKey('jwk', rsaJwkPrivate, { name: 'RSASSA-PKCS1-v1_5', hash: { name: 'SHA-256' } }, true, ['sign']);",
                    "  const rsaJwkPublicImported = await webcrypto.subtle.importKey('jwk', rsaJwkPublic, { name: 'RSASSA-PKCS1-v1_5', hash: { name: 'SHA-256' } }, true, ['verify']);",
                    "  const rsaJwkSignature = await webcrypto.subtle.sign({ name: 'RSASSA-PKCS1-v1_5' }, rsaJwkPrivateImported, Buffer.from('jwk rsa'));",
                    "  assert.strictEqual(await webcrypto.subtle.verify({ name: 'RSASSA-PKCS1-v1_5' }, rsaJwkPublicImported, rsaJwkSignature, Buffer.from('jwk rsa')), true);",
                    "  const ecJwkPublic = await webcrypto.subtle.exportKey('jwk', ecWeb.publicKey);",
                    "  const ecJwkImported = await webcrypto.subtle.importKey('jwk', ecJwkPublic, { name: 'ECDSA', namedCurve: 'P-256', hash: { name: 'SHA-256' } }, true, ['verify']);",
                    "  const ecJwkSignature = await webcrypto.subtle.sign({ name: 'ECDSA', hash: { name: 'SHA-256' } }, ecWeb.privateKey, Buffer.from('jwk ec'));",
                    "  assert.strictEqual(await webcrypto.subtle.verify({ name: 'ECDSA', hash: { name: 'SHA-256' } }, ecJwkImported, ecJwkSignature, Buffer.from('jwk ec')), true);",
                    "  globalThis.__cryptoDone = true;",
                    "})().catch((error) => { globalThis.__cryptoError = String(error && error.message); });");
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

        // WHATWG fetch through the OkHttp-backed HTTP client.
        try (JsRuntime fetchRuntime = new JsRuntime()) {
            try {
                Path fetchMain = Files.createTempFile("jsrt-fetch-", ".js");
                String fetchScript = String.join("\n",
                        "(async () => {",
                        "const http = require('node:http');",
                        "const assert = require('node:assert');",
                        "const server = http.createServer((req, res) => {",
                        "  const chunks = [];",
                        "  req.on('data', (chunk) => chunks.push(chunk));",
                        "  req.on('end', () => {",
                        "    if (req.url === '/upload') {",
                        "      assert.ok(String(req.headers['content-type']).indexOf('multipart/form-data') === 0);",
                        "      assert.ok(Buffer.concat(chunks).toString().indexOf('hello-file') !== -1);",
                        "      res.end('uploaded');",
                        "      return;",
                        "    }",
                        "    if (req.url === '/redirect') {",
                        "      res.statusCode = 302;",
                        "      res.setHeader('Location', '/get');",
                        "      res.end();",
                        "      return;",
                        "    }",
                        "    res.setHeader('X-Server', 'jsrt');",
                        "    res.end('fetch:' + req.method + ':' + req.url + ':' + Buffer.concat(chunks).toString());",
                        "  });",
                        "});",
                        "await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));",
                        "const port = server.address().port;",
                        "const timerRequest = http.request({ host: '127.0.0.1', port: port, path: '/get' });",
                        "assert.strictEqual(timerRequest.setTimeout(60000), timerRequest);",
                        "assert.strictEqual(timerRequest._timeout, 60000);",
                        "timerRequest.on('error', () => {});",
                        "timerRequest.end();",
                        "const response = await fetch('http://127.0.0.1:' + port + '/get', { headers: { 'x-test': 'yes' } });",
                        "assert.strictEqual(response.status, 200);",
                        "assert.strictEqual(response.headers.get('x-server'), 'jsrt');",
                        "assert.strictEqual(await response.text(), 'fetch:GET:/get:');",
                        "const post = await fetch('http://127.0.0.1:' + port + '/post', { method: 'POST', body: 'payload' });",
                        "assert.strictEqual(await post.text(), 'fetch:POST:/post:payload');",
                        "const redirected = await fetch('http://127.0.0.1:' + port + '/redirect');",
                        "assert.strictEqual(redirected.status, 200);",
                        "assert.strictEqual(redirected.redirected, true);",
                        "assert.strictEqual(await redirected.text(), 'fetch:GET:/get:');",
                        "const timeoutServer = http.createServer((request, response) => { setTimeout(() => response.end('slow'), 30); });",
                        "await new Promise((resolve) => timeoutServer.listen(0, '127.0.0.1', resolve));",
                        "const timeoutRequest = http.get({ host: '127.0.0.1', port: timeoutServer.address().port, path: '/' });",
                        "await new Promise((resolve) => {",
                        "  timeoutRequest.on('response', (response) => {",
                        "    assert.strictEqual(response.setTimeout(5000), response);",
                        "    response.on('data', () => {});",
                        "    response.on('end', resolve);",
                        "  });",
                        "  timeoutRequest.on('error', resolve);",
                        "});",
                        "timeoutServer.close();",
                        "const blobUrl = URL.createObjectURL(new Blob(['blob-body']));",
                        "const blobResponse = await fetch(blobUrl);",
                        "assert.strictEqual(await blobResponse.text(), 'blob-body');",
                        "URL.revokeObjectURL(blobUrl);",
                        "const uploadForm = new FormData();",
                        "uploadForm.append('name', 'alice');",
                        "uploadForm.append('file', new Blob(['hello-file'], { type: 'text/plain' }), 'note.txt');",
                        "const formDataRequest = new Request('http://x/', { method: 'POST', body: uploadForm });",
                        "assert.ok(String(formDataRequest.headers.get('content-type')).indexOf('multipart/form-data') === 0);",
                        "const parsedForm = await formDataRequest.formData();",
                        "assert.strictEqual(parsedForm.get('name'), 'alice');",
                        "assert.strictEqual(await parsedForm.get('file').text(), 'hello-file');",
                        "const uploadResponse = await fetch('http://127.0.0.1:' + port + '/upload', { method: 'POST', body: uploadForm });",
                        "assert.strictEqual(await uploadResponse.text(), 'uploaded');",
                        "const { ReadableStream } = require('node:stream/web');",
                        "const streamResponse = new Response(new ReadableStream({ start(controller) { controller.enqueue(Buffer.from('stream-body')); controller.close(); } }));",
                        "assert.strictEqual(await streamResponse.text(), 'stream-body');",
                        "const streamRequest = new Request('http://example.com/stream', { method: 'POST', body: new ReadableStream({ start(controller) { controller.enqueue(Buffer.from('request-stream')); controller.close(); } }) });",
                        "assert.strictEqual(await streamRequest.text(), 'request-stream');",
                        "server.close();",
                        "globalThis.__fetchDone = true;",
                        "})().catch((error) => { globalThis.__fetchError = String(error && error.message); });");
                Files.write(fetchMain, fetchScript.getBytes(StandardCharsets.UTF_8));
                check(fetchRuntime.runMain(fetchMain.toString()) == 0,
                        "fetch entry point ran");
                check("true".equals(fetchRuntime.eval("globalThis.__fetchDone === true")),
                        "fetch GET/POST round trip");
                check("undefined".equals(fetchRuntime.eval("String(globalThis.__fetchError)")),
                        "fetch reported no error");
                Files.deleteIfExists(fetchMain);
            } catch (IOException error) {
                check(false, "fetch test file: " + error.getMessage());
            }
        }

        // HTTP response trailers through OkHttp.
        try (JsRuntime trailersRuntime = new JsRuntime()) {
            try {
                Path trailersMain = Files.createTempFile("jsrt-http-trailers-", ".js");
                String trailersScript = String.join("\n",
                        "(async () => {",
                        "try {",
                        "const net = require('node:net');",
                        "const http = require('node:http');",
                        "const assert = require('node:assert');",
                        "const server = net.createServer((socket) => {",
                        "  let received = '';",
                        "  let sent = false;",
                        "  socket.on('data', (chunk) => {",
                        "    received += chunk;",
                        "    if (!sent && received.indexOf('\\r\\n\\r\\n') !== -1) {",
                        "      sent = true;",
                        "      socket.write('HTTP/1.1 200 OK\\r\\nContent-Type: text/plain\\r\\nTransfer-Encoding: chunked\\r\\nTrailer: x-checksum\\r\\nConnection: close\\r\\n\\r\\n5\\r\\nhello\\r\\n0\\r\\nx-checksum: abc\\r\\n\\r\\n');",
                        "    }",
                        "  });",
                        "});",
                        "await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));",
                        "const port = server.address().port;",
                        "await new Promise((resolve, reject) => {",
                        "  const request = http.request('http://127.0.0.1:' + port + '/', (response) => {",
                        "    let body = '';",
                        "    response.on('data', (chunk) => { body += chunk; });",
                        "    response.on('end', () => {",
                        "      try {",
                        "        assert.strictEqual(response.statusCode, 200);",
                        "        assert.strictEqual(body, 'hello');",
                        "        assert.strictEqual(response.trailers['x-checksum'], 'abc');",
                        "        resolve();",
                        "      } catch (error) { reject(error); }",
                        "    });",
                        "    response.on('error', reject);",
                        "  });",
                        "  request.on('error', reject);",
                        "  request.end();",
                        "});",
                        "server.close();",
                        "globalThis.__trailersDone = true;",
                        "} catch (error) {",
                        "  globalThis.__trailersError = String(error && error.message);",
                        "}",
                        "})();");
                Files.write(trailersMain, trailersScript.getBytes(StandardCharsets.UTF_8));
                check(trailersRuntime.runMain(trailersMain.toString()) == 0,
                        "HTTP trailers entry point ran");
                check("true".equals(trailersRuntime.eval("globalThis.__trailersDone === true")),
                        "HTTP response trailers through OkHttp");
                check("undefined".equals(trailersRuntime.eval("globalThis.__trailersError")),
                        "HTTP trailers reported no error");
                Files.deleteIfExists(trailersMain);
            } catch (IOException error) {
                check(false, "HTTP trailers test file: " + error.getMessage());
            }
        }

        // Internationalisation through JNI (Java/ART CLDR data).
        try (JsRuntime intlRuntime = new JsRuntime()) {
            try {
                Path intlMain = Files.createTempFile("jsrt-intl-", ".js");
                String intlScript = String.join("\n",
                        "const util = require('node:util');",
                        "const assert = require('node:assert');",
                        "const bufferModule = require('node:buffer');",
                        "const decoder = new util.TextDecoder('utf-8');",
                        "assert.strictEqual(decoder.decode(Buffer.from('hé😀')), 'hé😀');",
                        "const encoder = new util.TextEncoder();",
                        "assert.deepStrictEqual(Array.from(encoder.encode('hé')), [104, 195, 169]);",
                        "assert.strictEqual(bufferModule.transcode(Buffer.from('hi', 'utf16le'), 'utf16le', 'utf8').toString(), 'hi');",
                        "assert.strictEqual(new TextDecoder().decode(Buffer.from('abc')), 'abc');",
                        "assert.strictEqual(new TextEncoder().encode('A')[0], 65);",
                        "const en = new Intl.NumberFormat('en-US');",
                        "assert.ok(en.format(1234.5).indexOf('1,234.5') !== -1, en.format(1234.5));",
                        "const de = new Intl.NumberFormat('de-DE');",
                        "assert.ok(de.format(1234.5).indexOf('1.234,5') !== -1, de.format(1234.5));",
                        "const dt = new Intl.DateTimeFormat('en-US', { timeZone: 'UTC', year: 'numeric', month: '2-digit', day: '2-digit' });",
                        "const formatted = dt.format(new Date(Date.UTC(2026, 11, 9, 12)));",
                        "assert.ok(formatted.indexOf('12/09/2026') !== -1, formatted);",
                        "assert.ok(new Intl.Collator('en').compare('a', 'b') < 0);",
                        "assert.deepStrictEqual(Intl.getCanonicalLocales(['en-US', 'de-DE']), ['en-US', 'de-DE']);",
                        "assert.strictEqual(new Intl.PluralRules('en').select(1), 'one');",
                        "assert.ok(new Intl.RelativeTimeFormat('en').format(-1, 'day').indexOf('ago') !== -1);",
                        "assert.ok(new Intl.ListFormat('en').format(['a', 'b']).indexOf('and') !== -1);",
                        "assert.strictEqual(new Intl.DisplayNames('en', { type: 'language' }).of('fr'), 'fr');",
                        "assert.ok(new Intl.Segmenter('en', { granularity: 'word' }).segment('a b').length >= 3);",
                        "const parts = new Intl.DateTimeFormat('en-US', { timeZone: 'UTC', year: 'numeric', month: '2-digit', day: '2-digit' }).formatToParts(new Date(Date.UTC(2026, 11, 9)));",
                        "assert.ok(parts.some((part) => part.type === 'year' && part.value === '2026'));",
                        "assert.ok(parts.some((part) => part.type === 'month' && part.value === '12'));",
                        "const { Temporal } = require('node:temporal');",
                        "assert.strictEqual(Temporal.PlainDate.from('2020-01-31').add({ months: 1 }).toString(), '2020-02-29');",
                        "assert.strictEqual(Temporal.Instant.fromEpochMilliseconds(0).toString(), '1970-01-01T00:00:00Z');",
                        "assert.ok(Temporal.ZonedDateTime.from('2020-01-01T00:00[UTC]').toString().indexOf('[UTC]') !== -1);",
                        "globalThis.__intlDone = true;");
                Files.write(intlMain, intlScript.getBytes(StandardCharsets.UTF_8));
                check(intlRuntime.runMain(intlMain.toString()) == 0,
                        "intl entry point ran");
                check("true".equals(intlRuntime.eval("globalThis.__intlDone === true")),
                        "Intl/TextDecoder/transcode through JNI");
                Files.deleteIfExists(intlMain);
            } catch (IOException error) {
                check(false, "intl test file: " + error.getMessage());
            }
        }

        // Child processes through JNI Runtime.exec().
        try (JsRuntime childRuntime = new JsRuntime()) {
            try {
                Path childMain = Files.createTempFile("jsrt-child-", ".js");
                String childScript = String.join("\n",
                        "(async () => {",
                        "try {",
                        "const childProcess = require('node:child_process');",
                        "const assert = require('node:assert');",
                        "const child = childProcess.spawn('/bin/sh', ['-c', 'echo hello; echo err >&2; exit 3']);",
                        "let stdout = '';",
                        "let stderr = '';",
                        "child.stdout.on('data', (chunk) => { stdout += chunk; });",
                        "child.stderr.on('data', (chunk) => { stderr += chunk; });",
                        "const code = await new Promise((resolve) => child.on('close', resolve));",
                        "assert.strictEqual(code, 3);",
                        "assert.ok(stdout.includes('hello'), stdout);",
                        "assert.ok(stderr.includes('err'), stderr);",
                        "const echoed = childProcess.spawn('/bin/sh', ['-c', 'cat']);",
                        "let echoedOut = '';",
                        "echoed.stdout.on('data', (chunk) => { echoedOut += chunk; });",
                        "echoed.stdin.end('ping');",
                        "await new Promise((resolve) => echoed.on('close', resolve));",
                        "assert.strictEqual(echoedOut, 'ping');",
                        "const execResult = await new Promise((resolve) => {",
                        "  childProcess.exec('echo hi', (error, out, errOut) => resolve({ error, out, errOut }));",
                        "});",
                        "assert.strictEqual(execResult.error, null);",
                        "assert.strictEqual(String(execResult.out).trim(), 'hi');",
                        "const syncEcho = childProcess.spawnSync('/bin/echo', ['sync-hello']);",
                        "assert.strictEqual(syncEcho.status, 0);",
                        "assert.strictEqual(syncEcho.stdout.toString().trim(), 'sync-hello');",
                        "const syncFail = childProcess.spawnSync('/bin/sh', ['-c', 'echo bad >&2; exit 5']);",
                        "assert.strictEqual(syncFail.status, 5);",
                        "assert.ok(syncFail.stderr.toString().includes('bad'));",
                        "assert.strictEqual(childProcess.execSync('echo exec-sync', { encoding: 'utf8' }).trim(), 'exec-sync');",
                        "assert.strictEqual(childProcess.execFileSync('/bin/echo', ['file-sync'], { encoding: 'utf8' }).trim(), 'file-sync');",
                        "const forked = childProcess.fork('/bin/echo', ['fork-ok'], { execPath: '/bin/echo' });",
                        "let forkOut = '';",
                        "forked.stdout.on('data', (chunk) => { forkOut += chunk; });",
                        "await new Promise((resolve) => forked.on('close', resolve));",
                        "assert.ok(forkOut.includes('fork-ok'), forkOut);",
                        "const abortController = new AbortController();",
                        "const abortChild = childProcess.spawn('/bin/sleep', ['5'], { signal: abortController.signal });",
                        "abortChild.on('error', () => {});",
                        "const abortClose = new Promise((resolve) => abortChild.on('close', resolve));",
                        "abortController.abort();",
                        "await Promise.race([abortClose, new Promise((resolve, reject) => setTimeout(() => reject(new Error('abort timeout')), 2000))]);",
                        "assert.ok(abortChild.killed === true);",
                        "} catch (error) {",
                        "  globalThis.__childError = String(error && error.message);",
                        "} finally {",
                        "  globalThis.__childDone = true;",
                        "}",
                        "})();");
                Files.write(childMain, childScript.getBytes(StandardCharsets.UTF_8));
                check(childRuntime.runMain(childMain.toString()) == 0,
                        "child_process entry point ran");
                check("true".equals(childRuntime.eval("globalThis.__childDone === true")),
                        "spawn/stdin/exec through JNI Runtime.exec");
                Files.deleteIfExists(childMain);
            } catch (IOException error) {
                check(false, "child_process test file: " + error.getMessage());
            }
        }

        // TLS client through Java JSSE, with a local self-signed echo server.
        try (JsRuntime tlsRuntime = new JsRuntime()) {
            SSLServerSocket server = null;
            try {
                server = (SSLServerSocket) tlsServerContext().getServerSocketFactory()
                        .createServerSocket(0, 1, InetAddress.getLoopbackAddress());
                final SSLServerSocket runningServer = server;
                Thread serverThread = new Thread(() -> {
                    for (int accepted = 0; accepted < 2; accepted++) {
                        try (SSLSocket socket = (SSLSocket) runningServer.accept()) {
                            socket.startHandshake();
                            byte[] buffer = new byte[256];
                            int read = socket.getInputStream().read(buffer);
                            if (read > 0) {
                                socket.getOutputStream().write(buffer, 0, read);
                                socket.getOutputStream().flush();
                            }
                        } catch (Exception ignored) {
                        }
                    }
                });
                serverThread.setDaemon(true);
                serverThread.start();
                int port = server.getLocalPort();
                String tlsCertsDirectory = System.getProperty("jsrt.test.certs")
                        .replace("\\", "/");
                Path tlsMain = Files.createTempFile("jsrt-tls-", ".js");
                String tlsScript = String.join("\n",
                        "(async () => {",
                        "try {",
                        "const tls = require('node:tls');",
                        "const assert = require('node:assert');",
                        "assert.strictEqual(typeof tls.rootCertificates.length, 'number');",
                        "assert.strictEqual(typeof tls.getCipher(), 'undefined');",
                        "assert.strictEqual(typeof tls.createSecureServer === 'function' && typeof require('node:http2').Http2SecureServer === 'function', true);",
                        "const socket = tls.connect(" + port + ", '127.0.0.1', { rejectUnauthorized: false });",
                        "let received = '';",
                        "await new Promise((resolve, reject) => {",
                        "  socket.on('secureConnect', () => {",
                        "    const cert = socket.getPeerCertificate();",
                        "    assert.ok(cert.subject.indexOf('CN=localhost') !== -1, cert.subject);",
                        "    assert.strictEqual(typeof socket.getProtocol(), 'string');",
                        "    socket.write('tls-ping');",
                        "  });",
                        "  socket.on('data', (chunk) => {",
                        "    received += chunk;",
                        "    if (received.indexOf('tls-ping') !== -1) {",
                        "      socket.end();",
                        "      resolve();",
                        "    }",
                        "  });",
                        "  socket.on('error', reject);",
                        "  socket.on('close', () => resolve());",
                        "});",
                        "assert.strictEqual(received, 'tls-ping');",
                        "globalThis.__tlsDone = true;",
                        "const caCertificate = require('node:fs').readFileSync('" + tlsCertsDirectory + "/cert.pem', 'utf8');",
                        "const x509 = new (require('node:crypto').X509Certificate)(caCertificate);",
                        "assert.strictEqual(typeof x509.ca === 'boolean' && Array.isArray(x509.keyUsage), true);",
                        "assert.strictEqual(typeof x509.checkHost === 'function' && typeof x509.checkIssued === 'function' && typeof x509.verify === 'function' && typeof x509.toLegacyObject === 'function', true);",
                        "assert.strictEqual(typeof Intl.Collator('en').compare === 'function' && typeof Intl.DateTimeFormat('en').format === 'function' && typeof Intl.NumberFormat('en').format === 'function', true);",
                        "assert.strictEqual(new Intl.Collator('en').compare('a', 'b') === -1, true);",
                        "const caSocket = tls.connect(" + port + ", '127.0.0.1', { ca: caCertificate });",
                        "await new Promise((resolve, reject) => { caSocket.once('secureConnect', resolve); caSocket.once('error', reject); });",
                        "caSocket.end();",
                        "globalThis.__tlsCaOk = true;",
                        "} catch (error) {",
                        "  globalThis.__tlsError = String(error && error.message);",
                        "}",
                        "})();");
                Files.write(tlsMain, tlsScript.getBytes(StandardCharsets.UTF_8));
                check(tlsRuntime.runMain(tlsMain.toString()) == 0, "TLS entry point ran");
                check("true".equals(tlsRuntime.eval("globalThis.__tlsDone === true")),
                        "TLS handshake/echo/certificate through JNI");
                check("undefined".equals(tlsRuntime.eval("globalThis.__tlsError")),
                        "TLS client reported no error");
                check("true".equals(tlsRuntime.eval("globalThis.__tlsCaOk === true")),
                        "TLS custom CA trust");
                Files.deleteIfExists(tlsMain);
            } catch (Exception error) {
                check(false, "TLS test: " + error.getMessage());
            } finally {
                if (server != null) {
                    try {
                        server.close();
                    } catch (IOException ignored) {
                    }
                }
            }
        }

        // TLS server through JNI (SSLServerSocket) with the client above.
        try (JsRuntime tlsServerRuntime = new JsRuntime()) {
            try {
                String certsDirectory = System.getProperty("jsrt.test.certs")
                        .replace("\\", "\\\\");
                Path tlsServerMain = Files.createTempFile("jsrt-tls-server-", ".js");
                String tlsServerScript = String.join("\n",
                        "(async () => {",
                        "try {",
                        "const tls = require('node:tls');",
                        "const fs = require('node:fs');",
                        "const path = require('node:path');",
                        "const assert = require('node:assert');",
                        "const crypto = require('node:crypto');",
                        "const directory = '" + certsDirectory + "';",
                        "const cert = fs.readFileSync(path.join(directory, 'cert.pem'), 'utf8');",
                        "const key = fs.readFileSync(path.join(directory, 'key.pem'), 'utf8');",
                        "const certificate = new crypto.X509Certificate(cert);",
                        "assert.strictEqual(certificate.fingerprint256.length, 64);",
                        "assert.ok(certificate.raw.length > 0);",
                        "assert.strictEqual(certificate.publicKey.type, 'public');",
                        "assert.ok(typeof certificate.subject === 'string');",
                        "const secureContext = tls.createSecureContext({ cert: cert, key: key, ALPNProtocols: ['h2', 'http/1.1'] });",
                        "assert.strictEqual(secureContext.cert, cert);",
                        "assert.strictEqual(secureContext._jsrtSecureContext, true);",
                        "const server = tls.createServer({ secureContext: secureContext }, (socket) => {",
                        "  const localCertificate = socket.getCertificate();",
                        "  assert.ok(localCertificate.raw.length > 0 && typeof localCertificate.subject === 'string');",
                        "  socket.on('data', (chunk) => { socket.write('echo:' + chunk); socket.end(); });",
                        "});",
                        "await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));",
                        "const port = server.address().port;",
                        "assert.ok(port > 0);",
                        "const client = await new Promise((resolve, reject) => {",
                        "  const socket = tls.connect(port, '127.0.0.1', { rejectUnauthorized: false, ALPNProtocols: ['h2'] });",
                        "  socket.once('secureConnect', () => {",
                        "    assert.strictEqual(socket.alpnProtocol, 'h2');",
                        "    assert.ok(socket.getProtocol().indexOf('TLS') === 0, socket.getProtocol());",
                        "    assert.ok(socket.getCipher().name.length > 0);",
                        "    const peerCertificate = socket.getPeerCertificate();",
                        "    assert.ok(peerCertificate.serialNumber.length > 0);",
                        "    assert.strictEqual(peerCertificate.fingerprint256.length, 64);",
                        "    resolve(socket);",
                        "  });",
                        "  socket.once('error', reject);",
                        "});",
                        "const reply = await new Promise((resolve, reject) => {",
                        "  let data = '';",
                        "  client.on('data', (chunk) => { data += chunk; if (data === 'echo:server-ping') { resolve(data); } });",
                        "  client.on('error', reject);",
                        "  client.write('server-ping');",
                        "});",
                        "assert.strictEqual(reply, 'echo:server-ping');",
                        "client.end();",
                        "await new Promise((resolve) => server.close(resolve));",
                        "globalThis.__tlsServerDone = true;",
                        "} catch (error) {",
                        "  globalThis.__tlsServerError = String(error && error.message);",
                        "}",
                        "})();");
                Files.write(tlsServerMain, tlsServerScript.getBytes(StandardCharsets.UTF_8));
                check(tlsServerRuntime.runMain(tlsServerMain.toString()) == 0,
                        "TLS server entry point ran");
                check("true".equals(tlsServerRuntime.eval("globalThis.__tlsServerDone === true")),
                        "TLS server accept/echo through JNI");
                check("undefined".equals(tlsServerRuntime.eval("globalThis.__tlsServerError")),
                        "TLS server reported no error");
                Files.deleteIfExists(tlsServerMain);
            } catch (IOException error) {
                check(false, "TLS server test file: " + error.getMessage());
            }
        }

        // HTTPS server: TLS accept + llhttp HTTP parsing in one runtime.
        try (JsRuntime httpsRuntime = new JsRuntime()) {
            try {
                String certsDirectory = System.getProperty("jsrt.test.certs")
                        .replace("\\", "\\\\");
                Path httpsMain = Files.createTempFile("jsrt-https-", ".js");
                String httpsScript = String.join("\n",
                        "(async () => {",
                        "try {",
                        "const https = require('node:https');",
                        "const tls = require('node:tls');",
                        "const fs = require('node:fs');",
                        "const path = require('node:path');",
                        "const assert = require('node:assert');",
                        "const directory = '" + certsDirectory + "';",
                        "const cert = fs.readFileSync(path.join(directory, 'cert.pem'), 'utf8');",
                        "const key = fs.readFileSync(path.join(directory, 'key.pem'), 'utf8');",
                        "const server = https.createServer({ cert: cert, key: key }, (request, response) => {",
                        "  response.writeHead(200, { 'content-type': 'text/plain' });",
                        "  response.end('https hello');",
                        "});",
                        "await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));",
                        "const port = server.address().port;",
                        "const client = await new Promise((resolve, reject) => {",
                        "  const socket = tls.connect(port, '127.0.0.1', { rejectUnauthorized: false });",
                        "  socket.once('secureConnect', () => resolve(socket));",
                        "  socket.once('error', reject);",
                        "});",
                        "let responseText = '';",
                        "const finished = new Promise((resolve, reject) => {",
                        "  client.on('data', (chunk) => { responseText += chunk; });",
                        "  client.on('end', resolve);",
                        "  client.on('close', resolve);",
                        "  client.on('error', reject);",
                        "});",
                        "client.write('GET / HTTP/1.1\\r\\nHost: localhost\\r\\nConnection: close\\r\\n\\r\\n');",
                        "await finished;",
                        "assert.ok(responseText.indexOf(' 200 ') !== -1, responseText);",
                        "assert.ok(responseText.indexOf('https hello') !== -1, responseText);",
                        "client.end();",
                        "await new Promise((resolve) => server.close(resolve));",
                        "globalThis.__httpsDone = true;",
                        "} catch (error) {",
                        "  globalThis.__httpsError = String(error && error.message);",
                        "}",
                        "})();");
                Files.write(httpsMain, httpsScript.getBytes(StandardCharsets.UTF_8));
                check(httpsRuntime.runMain(httpsMain.toString()) == 0,
                        "HTTPS server entry point ran");
                check("true".equals(httpsRuntime.eval("globalThis.__httpsDone === true")),
                        "HTTPS server TLS+llhttp request through JNI");
                check("undefined".equals(httpsRuntime.eval("globalThis.__httpsError")),
                        "HTTPS server reported no error");
                Files.deleteIfExists(httpsMain);
            } catch (IOException error) {
                check(false, "HTTPS server test file: " + error.getMessage());
            }
        }

        // HTTP/2 client API transported through OkHttp.
        try (JsRuntime http2ClientRuntime = new JsRuntime()) {
            try {
                Path http2Main = Files.createTempFile("jsrt-http2-client-", ".js");
                String http2Script = String.join("\n",
                        "(async () => {",
                        "try {",
                        "const http = require('node:http');",
                        "const http2 = require('node:http2');",
                        "const assert = require('node:assert');",
                        "assert.strictEqual(http2.getDefaultSettings().headerTableSize, 4096);",
                        "const server = http.createServer((request, response) => {",
                        "  response.writeHead(200, { 'content-type': 'text/plain' });",
                        "  response.end('h2c client ' + request.url);",
                        "});",
                        "await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));",
                        "const port = server.address().port;",
                        "const session = http2.connect('http://127.0.0.1:' + port);",
                        "const stream = session.request({ ':path': '/hello', ':method': 'GET' });",
                        "const responsePromise = new Promise((resolve, reject) => {",
                        "  stream.on('response', resolve);",
                        "  stream.on('error', reject);",
                        "});",
                        "let body = '';",
                        "const endPromise = new Promise((resolve, reject) => {",
                        "  stream.on('data', (chunk) => { body += chunk; });",
                        "  stream.on('end', resolve);",
                        "  stream.on('error', reject);",
                        "});",
                        "stream.end();",
                        "const headers = await responsePromise;",
                        "assert.strictEqual(headers[':status'], 200);",
                        "await endPromise;",
                        "assert.strictEqual(body, 'h2c client /hello');",
                        "session.close();",
                        "await new Promise((resolve) => server.close(resolve));",
                        "globalThis.__http2ClientDone = true;",
                        "} catch (error) {",
                        "  globalThis.__http2ClientError = String(error && error.message);",
                        "}",
                        "})();");
                Files.write(http2Main, http2Script.getBytes(StandardCharsets.UTF_8));
                check(http2ClientRuntime.runMain(http2Main.toString()) == 0,
                        "HTTP/2 client entry point ran");
                check("true".equals(http2ClientRuntime.eval("globalThis.__http2ClientDone === true")),
                        "HTTP/2 client request/response through OkHttp");
                check("undefined".equals(http2ClientRuntime.eval("globalThis.__http2ClientError")),
                        "HTTP/2 client reported no error");
                Files.deleteIfExists(http2Main);
            } catch (IOException error) {
                check(false, "HTTP/2 client test file: " + error.getMessage());
            }
        }

        // HTTP/2 over TLS: nghttp2 server + OkHttp client with ALPN h2.
        try (JsRuntime http2SecureRuntime = new JsRuntime()) {
            try {
                String certsDirectory = System.getProperty("jsrt.test.certs")
                        .replace("\\", "\\\\");
                Path http2SecureMain = Files.createTempFile("jsrt-http2-secure-", ".js");
                String http2SecureScript = String.join("\n",
                        "(async () => {",
                        "try {",
                        "const http2 = require('node:http2');",
                        "const fs = require('node:fs');",
                        "const path = require('node:path');",
                        "const assert = require('node:assert');",
                        "const directory = '" + certsDirectory + "';",
                        "const cert = fs.readFileSync(path.join(directory, 'cert.pem'), 'utf8');",
                        "const key = fs.readFileSync(path.join(directory, 'key.pem'), 'utf8');",
                        "const server = http2.createSecureServer({ cert: cert, key: key }, (request, response) => {",
                        "  response.writeHead(200, { 'content-type': 'text/plain' });",
                        "  response.end('h2 secure ' + request.url);",
                        "});",
                        "await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));",
                        "const port = server.address().port;",
                        "const session = http2.connect('https://127.0.0.1:' + port, { rejectUnauthorized: false });",
                        "const stream = session.request({ ':path': '/secure', ':method': 'GET' });",
                        "const responsePromise = new Promise((resolve, reject) => {",
                        "  stream.on('response', resolve);",
                        "  stream.on('error', reject);",
                        "});",
                        "let body = '';",
                        "const endPromise = new Promise((resolve, reject) => {",
                        "  stream.on('data', (chunk) => { body += chunk; });",
                        "  stream.on('end', resolve);",
                        "  stream.on('error', reject);",
                        "});",
                        "stream.end();",
                        "const headers = await responsePromise;",
                        "assert.strictEqual(headers[':status'], 200);",
                        "await endPromise;",
                        "assert.strictEqual(body, 'h2 secure /secure');",
                        "session.close();",
                        "await new Promise((resolve) => server.close(resolve));",
                        "globalThis.__http2SecureDone = true;",
                        "} catch (error) {",
                        "  globalThis.__http2SecureError = String(error && error.message);",
                        "}",
                        "})();");
                Files.write(http2SecureMain, http2SecureScript.getBytes(StandardCharsets.UTF_8));
                check(http2SecureRuntime.runMain(http2SecureMain.toString()) == 0,
                        "HTTP/2 secure server entry point ran");
                check("true".equals(http2SecureRuntime.eval("globalThis.__http2SecureDone === true")),
                        "HTTP/2 over TLS with ALPN h2 through JNI/OkHttp");
                check("undefined".equals(http2SecureRuntime.eval("globalThis.__http2SecureError")),
                        "HTTP/2 secure server reported no error");
                Files.deleteIfExists(http2SecureMain);
            } catch (IOException error) {
                check(false, "HTTP/2 secure test file: " + error.getMessage());
            }
        }

        if (failures != 0) {
            System.err.println(failures + " check(s) failed");
            System.exit(1);
        }
        System.out.println("all JNI tests passed");
    }
}
