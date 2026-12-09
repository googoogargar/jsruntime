// node:tls — TLS client sockets through Java JSSE (JNI).
//
// connect() returns a TLSSocket (Duplex) and emits connect/secureConnect once
// the Java handshake completes. Reads are polled without occupying the general
// thread pool; writes and handshakes use the pool. Server sockets and client
// certificates are not implemented yet.
"use strict";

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

  getPeerCertificate() {
    if (!this._handle) {
      return {};
    }
    return native.peerCertificate(this._handle) || {};
  }

  getProtocol() {
    const certificate = this.getPeerCertificate();
    return certificate.protocol || null;
  }

  getCipher() {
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
  const socket = new TLSSocket(0, options);
  const host = options.host || "localhost";
  const port = Number(options.port);
  native
    .connect(host, port, {
      servername:
        options.servername !== undefined ? String(options.servername) : host,
      rejectUnauthorized: options.rejectUnauthorized !== false,
      timeout: options.timeout !== undefined ? Number(options.timeout) : 10000,
    })
    .then(
      (handle) => {
        socket._attach(handle);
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

module.exports = {
  connect: connect,
  TLSSocket: TLSSocket,
  createSecureContext: function () {
    return {};
  },
  DEFAULT_MIN_VERSION: "TLSv1.2",
  DEFAULT_MAX_VERSION: "TLSv1.3",
};
