// node:net — TCP sockets and servers on POSIX sockets + epoll.
"use strict";

const { Duplex } = require("node:stream");
const { EventEmitter } = require("node:events");
const dns = require("node:dns");
const process = require("node:process");
const native = globalThis.__jsrt_net;

const SOCK_STREAM = 1;

function isIP(value) {
  const text = String(value);
  if (text.length === 0) {
    return 0;
  }
  if (text.indexOf(":") !== -1) {
    return /^[0-9a-fA-F:]+$/.test(text) && text.indexOf("::") !== -1 ? 6 : 0;
  }
  const parts = text.split(".");
  if (parts.length !== 4) {
    return 0;
  }
  for (const part of parts) {
    if (!/^[0-9]{1,3}$/.test(part) || Number(part) > 255) {
      return 0;
    }
  }
  return 4;
}

function isIPv4(value) {
  return isIP(value) === 4;
}

function isIPv6(value) {
  return isIP(value) === 6;
}

function familyOf(address) {
  return address.indexOf(":") !== -1 ? 6 : 4;
}

function ipv4Bytes(address) {
  const parts = String(address).split(".");
  if (parts.length !== 4) {
    throw new TypeError("invalid IPv4 address: " + address);
  }
  return parts.map((part) => {
    const value = Number(part);
    if (!Number.isInteger(value) || value < 0 || value > 255) {
      throw new TypeError("invalid IPv4 address: " + address);
    }
    return value;
  });
}

function ipv6Bytes(address) {
  const text = String(address);
  const halves = text.split("::");
  if (halves.length > 2) {
    throw new TypeError("invalid IPv6 address: " + address);
  }
  const head = halves[0] !== "" ? halves[0].split(":") : [];
  const tail = halves.length === 2 && halves[1] !== "" ? halves[1].split(":") : [];
  const groups = [];
  for (const part of head.concat(tail)) {
    if (part.indexOf(".") !== -1) {
      const bytes = ipv4Bytes(part);
      groups.push(((bytes[0] << 8) | bytes[1]).toString(16));
      groups.push(((bytes[2] << 8) | bytes[3]).toString(16));
    } else {
      groups.push(part);
    }
  }
  const missing = 8 - groups.length;
  if (missing < 0 || (halves.length === 1 && missing !== 0)) {
    throw new TypeError("invalid IPv6 address: " + address);
  }
  const expanded = head.concat(new Array(missing).fill("0"), tail);
  const bytes = [];
  for (const group of expanded) {
    const value = parseInt(group === "" ? "0" : group, 16);
    if (!Number.isInteger(value) || value < 0 || value > 0xffff) {
      throw new TypeError("invalid IPv6 address: " + address);
    }
    bytes.push(value >> 8, value & 0xff);
  }
  if (bytes.length !== 16) {
    throw new TypeError("invalid IPv6 address: " + address);
  }
  return bytes;
}

function addressBytes(address, family) {
  return family === 6 ? ipv6Bytes(address) : ipv4Bytes(address);
}

function matchesPrefix(candidate, network, prefix) {
  let bits = prefix;
  for (let i = 0; i < candidate.length && bits > 0; i++) {
    const take = Math.min(8, bits);
    const mask = take === 8 ? 0xff : (0xff << (8 - take)) & 0xff;
    if ((candidate[i] & mask) !== (network[i] & mask)) {
      return false;
    }
    bits -= take;
  }
  return true;
}

function compareBytes(left, right) {
  for (let i = 0; i < left.length && i < right.length; i++) {
    if (left[i] !== right[i]) {
      return left[i] < right[i] ? -1 : 1;
    }
  }
  return 0;
}

class BlockList {
  constructor() {
    this.rules = [];
  }

  _family(address, type) {
    if (type === "ipv4") {
      return 4;
    }
    if (type === "ipv6") {
      return 6;
    }
    return isIP(address) === 6 ? 6 : 4;
  }

  addRule(rule, type) {
    if (typeof rule === "string") {
      const slash = rule.indexOf("/");
      if (slash !== -1) {
        return this.addSubnet(rule.slice(0, slash), Number(rule.slice(slash + 1)), type);
      }
      const dash = rule.indexOf("-");
      if (dash !== -1) {
        return this.addRange(rule.slice(0, dash), rule.slice(dash + 1), type);
      }
      return this.addAddress(rule, type);
    }
    if (rule !== null && typeof rule === "object") {
      if (rule.address !== undefined) {
        return this.addAddress(String(rule.address), type);
      }
      if (rule.subnet !== undefined) {
        return this.addSubnet(String(rule.subnet.address || rule.subnet),
                              Number(rule.subnet.prefix !== undefined
                                ? rule.subnet.prefix : rule.prefix), type);
      }
      if (rule.start !== undefined && rule.end !== undefined) {
        return this.addRange(String(rule.start), String(rule.end), type);
      }
    }
    const error = new TypeError("invalid BlockList rule");
    error.code = "ERR_INVALID_ARG_VALUE";
    throw error;
  }

  addAddress(address, type) {
    const family = this._family(address, type);
    this.rules.push({
      type: "address",
      family: family === 6 ? "ipv6" : "ipv4",
      address: addressBytes(address, family),
    });
    return this;
  }

  addRange(start, end, type) {
    const family = this._family(start, type);
    this.rules.push({
      type: "range",
      family: family === 6 ? "ipv6" : "ipv4",
      start: addressBytes(start, family),
      end: addressBytes(end, family),
    });
    return this;
  }

  addSubnet(network, prefix, type) {
    const family = this._family(network, type);
    const maximum = family === 6 ? 128 : 32;
    const bits = Number(prefix);
    if (!Number.isInteger(bits) || bits < 0 || bits > maximum) {
      throw new RangeError("invalid prefix: " + prefix);
    }
    this.rules.push({
      type: "subnet",
      family: family === 6 ? "ipv6" : "ipv4",
      network: addressBytes(network, family),
      prefix: bits,
    });
    return this;
  }

  check(address, type) {
    const family = this._family(address, type);
    const candidate = addressBytes(address, family);
    for (const rule of this.rules) {
      if ((rule.family === "ipv6" ? 6 : 4) !== family) {
        continue;
      }
      if (rule.type === "address" && compareBytes(candidate, rule.address) === 0) {
        return true;
      }
      if (rule.type === "subnet" &&
          matchesPrefix(candidate, rule.network, rule.prefix)) {
        return true;
      }
      if (rule.type === "range" &&
          compareBytes(candidate, rule.start) >= 0 &&
          compareBytes(candidate, rule.end) <= 0) {
        return true;
      }
    }
    return false;
  }
}

class Socket extends Duplex {
  constructor(options) {
    super(options || {});
    this._asyncId = 0;
    this._asyncListenerMap = null;
    const asyncHooks = globalThis.__jsrt_async_hooks;
    if (asyncHooks) {
      this._asyncId = asyncHooks.init("TCPWRAP");
    }
    this._handle = null;
    this.connecting = false;
    this.bytesRead = 0;
    this.bytesWritten = 0;
    this._reading = false;
    this._closed = false;
    this._readEnded = false;
    this.localAddress = null;
    this.localPort = 0;
    this.localFamily = "";
    this.remoteAddress = null;
    this.remotePort = 0;
    this.remoteFamily = "";
    this._timeout = 0;
    this._timeoutTimer = null;
    if (options && options.handle !== undefined) {
      this._attach(options.handle);
    }
  }

  _attach(handle) {
    this._handle = handle;
    const local = native.getsockname(handle);
    if (local) {
      this.localAddress = local.address;
      this.localPort = local.port;
      this.localFamily = local.family === 6 ? "IPv6" : "IPv4";
    }
    try {
      const remote = native.getpeername(handle);
      if (remote) {
        this.remoteAddress = remote.address;
        this.remotePort = remote.port;
        this.remoteFamily = remote.family === 6 ? "IPv6" : "IPv4";
      }
    } catch (ignored) {
      /* not connected yet */
    }
    this._startReading();
  }

  connect() {
    const args = Array.prototype.slice.call(arguments);
    let options = {};
    if (args[0] !== null && typeof args[0] === "object") {
      options = Object.assign({}, args[0]);
    } else {
      options.port = args[0];
      if (typeof args[1] === "string") {
        options.host = args[1];
      } else if (typeof args[1] === "function") {
        options.callback = args[1];
      }
      if (typeof args[2] === "function") {
        options.callback = args[2];
      }
    }
    const callback = options.callback;
    const host = options.host !== undefined ? String(options.host) : "localhost";
    const port = Number(options.port);
    if (!Number.isInteger(port) || port < 0 || port > 65535) {
      const error = new RangeError('The value of "options.port" is out of range');
      error.code = "ERR_SOCKET_BAD_PORT";
      throw error;
    }
    this.connecting = true;
    const self = this;
    if (options.signal !== undefined && options.signal !== null) {
      const signal = options.signal;
      const abortError = function () {
        const error = new Error("The operation was aborted");
        error.name = "AbortError";
        error.code = "ABORT_ERR";
        return error;
      };
      if (signal.aborted) {
        process.nextTick(function () {
          self.connecting = false;
          self.emit("error", abortError());
          self.destroy();
        });
        return this;
      }
      const onAbort = function () {
        if (!self.connecting) {
          return;
        }
        self.connecting = false;
        self.emit("error", abortError());
        self.destroy();
      };
      signal.addEventListener("abort", onAbort, { once: true });
      this._connectAbortListener = onAbort;
      this._connectAbortSignal = signal;
    }
    dns.promises
      .lookup(host, {
        family: options.family || 0,
        all: options.autoSelectFamily !== false,
      })
      .then(function (addresses) {
        const candidates = Array.isArray(addresses) ? addresses : [addresses];
        if (candidates.length === 0) {
          throw new Error("getaddrinfo ENOTFOUND");
        }
        /* Node tries every resolved address when a host has both IPv6 and
         * IPv4 records; a server bound only to IPv4 must still be reachable
         * via 'localhost'. */
        const attempt = function (index, lastError) {
          if (index >= candidates.length) {
            throw lastError !== undefined ? lastError : new Error("connect ECONNREFUSED");
          }
          const entry = candidates[index];
          const address = typeof entry === "string" ? entry : entry.address;
          const family = familyOf(address);
          const handle = native.create(family, SOCK_STREAM);
          return native.connect(handle, address, port).then(
            function () { return handle; },
            function (error) {
              try { native.close(handle); } catch (ignored) {}
              if (options.autoSelectFamily === false) {
                throw error;
              }
              return attempt(index + 1, error);
            }
          );
        };
        return attempt(0);
      })
      .then(
        function (handle) {
          if (self._closed) {
            native.close(handle);
            return;
          }
          self.connecting = false;
          if (self._connectAbortSignal !== undefined) {
            self._connectAbortSignal.removeEventListener("abort",
                                                         self._connectAbortListener);
            self._connectAbortSignal = undefined;
          }
          self._attach(handle);
          self.emit("connect");
          self.emit("ready");
          if (typeof callback === "function") {
            callback();
          }
        },
        function (error) {
          self.connecting = false;
          if (self._connectAbortSignal !== undefined) {
            self._connectAbortSignal.removeEventListener("abort",
                                                         self._connectAbortListener);
            self._connectAbortSignal = undefined;
          }
          self.destroy(error);
        }
      );
    return this;
  }

  _startReading() {
    if (this._reading || this._handle === null || this._closed) {
      return;
    }
    this._reading = true;
    const self = this;
    (async function readLoop() {
      try {
        for (;;) {
          if (self._closed || self._handle === null) {
            break;
          }
          const chunk = await native.read(self._handle, 65536);
          if (self._closed) {
            break;
          }
          if (chunk === null) {
            self._readEnded = true;
            self.push(null);
            if (self.writableEnded || self.writableFinished) {
              self.destroy();
            } else if (self.allowHalfOpen !== true) {
              self.end();
            }
            break;
          }
          const buffer = Buffer.from(chunk);
          self.bytesRead += buffer.length;
          if (!self.push(buffer)) {
            break;
          }
        }
      } catch (error) {
        if (!self._closed) {
          self.destroy(error);
        }
      } finally {
        self._reading = false;
      }
    })();
  }

  _read() {
    this._startReading();
  }

  _write(chunk, encoding, callback) {
    if (this._handle === null) {
      callback(new Error("Socket is not connected"));
      return;
    }
    this.bytesWritten += Buffer.byteLength(chunk, encoding);
    native.write(this._handle, chunk).then(
      () => callback(),
      (error) => callback(error)
    );
  }

  _final(callback) {
    if (this._handle !== null) {
      try {
        native.shutdown(this._handle, 1);
      } catch (ignored) {
        /* half-close best effort */
      }
    }
    callback();
    if (this._readEnded) {
      this.destroy();
    }
  }

  _wrapAsyncListener(listener) {
    const asyncHooks = globalThis.__jsrt_async_hooks;
    if (!asyncHooks || !this._asyncId || typeof listener !== "function") {
      return listener;
    }
    if (this._asyncListenerMap === null) {
      this._asyncListenerMap = new Map();
    }
    const existing = this._asyncListenerMap.get(listener);
    if (existing !== undefined) {
      return existing;
    }
    const asyncId = this._asyncId;
    const wrapped = function () {
      asyncHooks.before(asyncId);
      try {
        return listener.apply(this, arguments);
      } finally {
        asyncHooks.after(asyncId);
      }
    };
    wrapped.listener = listener;
    this._asyncListenerMap.set(listener, wrapped);
    return wrapped;
  }

  on(event, listener) {
    return super.on(event, this._wrapAsyncListener(listener));
  }

  addListener(event, listener) {
    return this.on(event, listener);
  }

  once(event, listener) {
    return super.once(event, this._wrapAsyncListener(listener));
  }

  off(event, listener) {
    if (this._asyncListenerMap !== null) {
      const wrapped = this._asyncListenerMap.get(listener);
      if (wrapped !== undefined) {
        return super.off(event, wrapped);
      }
    }
    return super.off(event, listener);
  }

  removeListener(event, listener) {
    return this.off(event, listener);
  }

  destroySoon() {
    if (this.writableEnded) {
      this.destroy();
    } else {
      this.end();
    }
  }

  destroy(error) {
    if (this._closed) {
      return this;
    }
    this._closed = true;
    if (this._asyncId) {
      const asyncHooks = globalThis.__jsrt_async_hooks;
      if (asyncHooks) {
        asyncHooks.destroy(this._asyncId);
      }
      this._asyncId = 0;
    }
    this._reading = false;
    if (this._timeoutTimer !== null) {
      clearTimeout(this._timeoutTimer);
      this._timeoutTimer = null;
    }
    if (this._handle !== null) {
      const handle = this._handle;
      this._handle = null;
      try {
        native.close(handle);
      } catch (ignored) {
        /* already closed */
      }
    }
    return super.destroy(error);
  }

  setNoDelay(enable) {
    if (this._handle !== null) {
      native.setNoDelay(this._handle, enable !== false);
    }
    return this;
  }

  setKeepAlive(enable) {
    if (this._handle !== null) {
      native.setKeepAlive(this._handle, enable !== false);
    }
    return this;
  }

  setTimeout(milliseconds, callback) {
    this._timeout = Number(milliseconds);
    if (typeof callback === "function") {
      this.once("timeout", callback);
    }
    if (this._timeoutTimer !== null) {
      clearTimeout(this._timeoutTimer);
      this._timeoutTimer = null;
    }
    if (this._timeout > 0) {
      const self = this;
      this._timeoutTimer = setTimeout(function () {
        self.emit("timeout");
      }, this._timeout);
    }
    return this;
  }

  get pending() {
    return this.connecting;
  }

  get readyState() {
    if (this._closed || this.destroyed) {
      return "closed";
    }
    if (this.connecting) {
      return "opening";
    }
    if (this._readEnded) {
      return this.writableEnded ? "closed" : "writeOnly";
    }
    if (this.writableEnded) {
      return "readOnly";
    }
    return "open";
  }

  resetAndDestroy() {
    if (this._handle !== null) {
      try {
        native.reset(this._handle);
      } catch (ignored) {
        /* best effort */
      }
    }
    this.destroy();
    return this;
  }

  address() {
    if (this._handle === null) {
      return null;
    }
    return native.getsockname(this._handle);
  }

  get pending() {
    return this.connecting;
  }
}

class Server extends EventEmitter {
  constructor(options, connectionListener) {
    super();
    if (typeof options === "function") {
      connectionListener = options;
      options = {};
    }
    this._options = options || {};
    this._sockets = new Set();
    this._handle = null;
    this._listening = false;
    this._accepting = false;
    this.connections = 0;
    this.maxConnections = undefined;
    if (typeof connectionListener === "function") {
      this.on("connection", connectionListener);
    }
  }

  listen() {
    const args = Array.prototype.slice.call(arguments);
    let port = 0;
    let host = "0.0.0.0";
    let backlog = 511;
    let callback = null;
    if (args[0] !== null && typeof args[0] === "object") {
      const options = args[0];
      port = options.port !== undefined ? Number(options.port) : 0;
      host = options.host !== undefined ? String(options.host) : "0.0.0.0";
      if (options.backlog !== undefined) {
        backlog = Number(options.backlog);
      }
      callback = args[1];
    } else {
      port = args[0] !== undefined ? Number(args[0]) : 0;
      if (typeof args[1] === "string") {
        host = args[1];
        callback = args[2];
      } else {
        callback = args[1];
      }
      if (typeof callback !== "function") {
        callback = null;
      }
    }
    const self = this;
    this._handle = native.create(familyOf(host), SOCK_STREAM);
    native.bind(this._handle, host, port);
    native.listen(this._handle, backlog);
    this._listening = true;
    this._accepting = true;
    this._acceptLoop();
    process.nextTick(function () {
      self.emit("listening");
      if (callback !== null) {
        callback();
      }
    });
    return this;
  }

  async _acceptLoop() {
    while (this._accepting && this._handle !== null) {
      let id;
      try {
        id = await native.accept(this._handle);
      } catch (error) {
        break;
      }
      if (id === null || id === undefined) {
        break;
      }
      if (this.maxConnections !== undefined &&
          this.connections >= this.maxConnections) {
        native.close(id);
        continue;
      }
      this.connections++;
      const socket = new Socket({ handle: id });
      this._sockets.add(socket);
      socket.once("close", () => { this._sockets.delete(socket); });
      this.emit("connection", socket);
    }
  }

  getConnections(callback) {
    process.nextTick(() => {
      callback(null, this._sockets.size);
    });
  }

  closeAllConnections() {
    for (const socket of this._sockets) {
      socket.destroy();
    }
    this._sockets.clear();
  }

  closeIdleConnections() {
    return undefined;
  }

  address() {
    if (this._handle === null) {
      return null;
    }
    return native.getsockname(this._handle);
  }

  close(callback) {
    if (this._asyncId) {
      const asyncHooks = globalThis.__jsrt_async_hooks;
      if (asyncHooks) {
        asyncHooks.destroy(this._asyncId);
      }
      this._asyncId = 0;
    }
    this._accepting = false;
    this._listening = false;
    const handle = this._handle;
    this._handle = null;
    if (handle !== null) {
      native.close(handle);
    }
    this.emit("close");
    if (typeof callback === "function") {
      process.nextTick(callback);
    }
    return this;
  }

  ref() {
    if (this._handle !== null && typeof native.ref === "function") {
      native.ref(this._handle);
    }
    return this;
  }

  unref() {
    if (this._handle !== null && typeof native.unref === "function") {
      native.unref(this._handle);
    }
    return this;
  }

  get listening() {
    return this._listening;
  }
}

function createServer(options, connectionListener) {
  return new Server(options, connectionListener);
}

function createConnection() {
  const socket = new Socket();
  return socket.connect.apply(socket, arguments);
}

function connect() {
  return createConnection.apply(null, arguments);
}

module.exports = {
  BlockList: BlockList,
  Socket: Socket,
  Server: Server,
  Stream: Socket,
  createServer: createServer,
  createConnection: createConnection,
  connect: connect,
  isIP: isIP,
  isIPv4: isIPv4,
  isIPv6: isIPv6,
};
