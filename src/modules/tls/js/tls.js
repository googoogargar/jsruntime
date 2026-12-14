// node:tls — TLS client sockets through Java JSSE (JNI).
//
// connect() returns a TLSSocket (Duplex) and emits connect/secureConnect once
// the Java handshake completes. Reads are polled without occupying the general
// thread pool; writes and handshakes use the pool. Server sockets and client
// certificates are not implemented yet.
"use strict";

const { EventEmitter } = require("node:events");
const { Duplex } = require("node:stream");
const { Buffer } = require("node:buffer");
const process = require("node:process");
const native = globalThis.__jsrt_tls;

class TLSSocket extends Duplex {
  constructor(handle, options) {
    super();
    this._handle = handle || 0;
    this._options = options || {};
    this.encrypted = true;
    this.authorized = this._options.rejectUnauthorized !== false;
    this.authorizationError = null;
    this._pumpStarted = false;
    if (this._handle) {
      this._startPump();
    }
  }

  _attach(handle) {
    this._handle = handle;
    this._startPump();
  }

  _read() {
    if (this._readWaiter) {
      const waiter = this._readWaiter;
      this._readWaiter = null;
      waiter();
    }
  }

  async _startPump() {
    if (this._pumpStarted) {
      return;
    }
    this._pumpStarted = true;
    try {
      for (;;) {
        if (!this._handle) {
          return;
        }
        const chunk = native.readAvailable(this._handle, 65536);
        if (chunk === null) {
          this.push(null);
          return;
        }
        if (chunk !== undefined) {
          if (!this.push(Buffer.from(chunk))) {
            await new Promise((resolve) => {
              this._readWaiter = resolve;
            });
          }
          continue;
        }
        await new Promise((resolve) => setTimeout(resolve, 5));
      }
    } catch (error) {
      this.destroy(error);
    }
  }

  _write(chunk, encoding, callback) {
    if (!this._handle) {
      callback(new Error("TLS socket is not connected"));
      return;
    }
    native.write(this._handle, Buffer.from(chunk)).then(
      () => callback(),
      (error) => callback(error)
    );
  }

  _final(callback) {
    callback();
    process.nextTick(() => this.destroy());
  }

  getCertificate() {
    if (this._options.cert === undefined || this._options.cert === null) {
      return {};
    }
    if (this._certificate === undefined) {
      const { X509Certificate } = require("node:crypto");
      const certificate = new X509Certificate(String(this._options.cert));
      this._certificate = {
        subject: certificate.subject,
        issuer: certificate.issuer,
        valid_from: certificate.validFrom,
        valid_to: certificate.validTo,
        serialNumber: certificate.serialNumber,
        fingerprint: certificate.fingerprint,
        fingerprint256: certificate.fingerprint256,
        raw: certificate.raw,
      };
    }
    return this._certificate;
  }

  getPeerCertificate() {
    if (!this._handle) {
      return {};
    }
    return native.peerCertificate(this._handle) || {};
  }

  getProtocol() {
    if (this._handle !== null && this._handle !== undefined &&
        typeof native.sessionInfo === "function") {
      return native.sessionInfo(this._handle).protocol || null;
    }
    const certificate = this.getPeerCertificate();
    return certificate.protocol || null;
  }

  getCipher() {
    if (this._handle !== null && this._handle !== undefined &&
        typeof native.sessionInfo === "function") {
      const info = native.sessionInfo(this._handle);
      return {
        name: info.cipher || "TLS",
        standardName: info.cipher || null,
        version: info.protocol || "TLS",
      };
    }
    return { name: "TLS", version: this.getProtocol() || "TLS" };
  }

  setNoDelay() {
    return this;
  }

  setTimeout() {
    return this;
  }

  destroy(error) {
    if (this._handle) {
      native.close(this._handle);
      this._handle = 0;
    }
    super.destroy(error);
    return this;
  }
}

function connect() {
  let options = {};
  let callback = null;
  const args = Array.prototype.slice.call(arguments);
  if (args.length > 0 && typeof args[0] === "object" && args[0] !== null) {
    options = Object.assign({}, args[0]);
    callback = typeof args[1] === "function" ? args[1] : null;
  } else {
    const port = Number(args[0]);
    let index = 1;
    let host = "localhost";
    if (typeof args[index] === "string") {
      host = args[index];
      index++;
    }
    if (args[index] !== null && typeof args[index] === "object") {
      options = Object.assign({}, args[index]);
      index++;
    }
    if (typeof args[index] === "function") {
      callback = args[index];
    }
    options.port = port;
    options.host = host;
  }
  applySecureContext(options);
  const socket = new TLSSocket(0, options);
  const host = options.host || "localhost";
  const port = Number(options.port);
  native
    .connect(host, port, {
      servername:
        options.servername !== undefined ? String(options.servername) : host,
      rejectUnauthorized: options.rejectUnauthorized !== false,
      timeout: options.timeout !== undefined ? Number(options.timeout) : 10000,
      ALPNProtocols: options.ALPNProtocols,
      ca: options.ca,
    })
    .then(
      (handle) => {
        socket._attach(handle);
        socket.alpnProtocol = native.alpnProtocol(handle);
        process.nextTick(() => {
          socket.emit("connect");
          socket.emit("secureConnect");
          if (typeof callback === "function") {
            callback.call(socket);
          }
        });
      },
      (error) => socket.destroy(error)
    );
  return socket;
}

const SECURE_CONTEXT_FIELDS = [
  "cert", "key", "ca", "ciphers", "minVersion", "maxVersion",
  "ALPNProtocols", "passphrase", "secureProtocol",
];

function createSecureContext(options) {
  options = options || {};
  const context = {};
  for (const field of SECURE_CONTEXT_FIELDS) {
    if (options[field] !== undefined) {
      context[field] = options[field];
    }
  }
  context._jsrtSecureContext = true;
  return context;
}

function applySecureContext(options) {
  if (options === null || options === undefined ||
      options.secureContext === null || options.secureContext === undefined) {
    return options || {};
  }
  const context = options.secureContext;
  for (const field of SECURE_CONTEXT_FIELDS) {
    if (options[field] === undefined && context[field] !== undefined) {
      options[field] = context[field];
    }
  }
  return options;
}

class Server extends EventEmitter {
  constructor(options, listener) {
    super();
    this._options = applySecureContext(Object.assign({}, options || {}));
    this._serverId = 0;
    this._port = 0;
    this._host = "0.0.0.0";
    this._closed = true;
    this._sockets = new Set();
    if (typeof listener === "function") {
      this.on("secureConnection", listener);
    }
  }

  listen(port, host, callback) {
    if (typeof host === "function") {
      callback = host;
      host = "0.0.0.0";
    }
    this._host = host === undefined ? "0.0.0.0" : String(host);
    this._serverId = native.serverCreate(
      String(this._options.cert || ""),
      String(this._options.key || ""),
      Number(port) || 0,
      this._host,
      this._options.ALPNProtocols
    );
    this._port = native.serverPort(this._serverId);
    this._closed = false;
    process.nextTick(() => {
      this.emit("listening");
      if (typeof callback === "function") {
        callback();
      }
    });
    this._acceptLoop();
    return this;
  }

  _acceptLoop() {
    if (this._closed || !this._serverId) {
      return;
    }
    native.serverAccept(this._serverId).then(
      (handle) => {
        if (this._closed) {
          native.close(handle);
          return;
        }
        const socket = new TLSSocket(handle, {
          rejectUnauthorized: false,
          cert: this._options.cert,
        });
        socket.encrypted = true;
        socket.alpnProtocol = native.alpnProtocol(handle);
        this._sockets.add(socket);
        socket.once("close", () => this._sockets.delete(socket));
        this.emit("secureConnection", socket);
        this.emit("connection", socket);
        this._acceptLoop();
      },
      (error) => {
        if (!this._closed) {
          this.emit("error", error);
        }
      }
    );
  }

  address() {
    if (this._closed) {
      return null;
    }
    return { address: this._host, family: "IPv4", port: this._port };
  }

  close(callback) {
    if (this._closed) {
      if (typeof callback === "function") {
        process.nextTick(callback);
      }
      return this;
    }
    this._closed = true;
    if (this._serverId) {
      native.serverClose(this._serverId);
      this._serverId = 0;
    }
    for (const socket of this._sockets) {
      socket.destroy();
    }
    this._sockets.clear();
    process.nextTick(() => {
      this.emit("close");
      if (typeof callback === "function") {
        callback();
      }
    });
    return this;
  }
}

function createServer(options, listener) {
  if (typeof options === "function") {
    listener = options;
    options = {};
  }
  return new Server(options, listener);
}

module.exports = {
  connect: connect,
  createServer: createServer,
  createSecureServer: createServer,
  Server: Server,
  TLSSocket: TLSSocket,
  createSecureContext: createSecureContext,
  rootCertificates: [],
  getCipher: function () { return undefined; },
  DEFAULT_MIN_VERSION: "TLSv1.2",
  DEFAULT_MAX_VERSION: "TLSv1.3",
};
