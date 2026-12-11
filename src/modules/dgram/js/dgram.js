// node:dgram — UDP sockets on POSIX + epoll (via the net socket layer).
"use strict";

require("node:net"); // installs the shared __jsrt_net socket primitives

const { EventEmitter } = require("node:events");
const process = require("node:process");
const native = globalThis.__jsrt_net;

const SOCK_DGRAM = 2;

function familyOf(type) {
  return type === "udp6" ? 6 : 4;
}

class Socket extends EventEmitter {
  constructor(options) {
    super();
    options = options || {};
    this.type = options.type === "udp6" ? "udp6" : "udp4";
    this._handle = native.create(familyOf(this.type), SOCK_DGRAM);
    this._closed = false;
    this._receiving = false;
    this._bound = false;
    this._connected = false;
    this._remote = null;
  }

  connect(port, address, callback) {
    if (typeof address === "function") {
      callback = address;
      address = undefined;
    }
    if (typeof port === "object" && port !== null) {
      callback = typeof address === "function" ? address : callback;
      address = port.address;
      port = port.port;
    }
    if (!this._bound) {
      this.bind(0);
    }
    const host = address !== undefined ? String(address)
      : this.type === "udp6" ? "::1" : "127.0.0.1";
    const remotePort = Number(port);
    const self = this;
    this._connected = true;
    this._remote = { address: host, port: remotePort,
                     family: this.type === "udp6" ? "IPv6" : "IPv4" };
    this._startReceiving();
    process.nextTick(function () {
      self.emit("connect");
      if (typeof callback === "function") {
        callback();
      }
    });
    return this;
  }

  disconnect(callback) {
    if (this._connected) {
      this._connected = false;
      this._remote = null;
      this.emit("disconnect");
    }
    if (typeof callback === "function") {
      process.nextTick(callback);
    }
    return this;
  }

  remoteAddress() {
    return this._remote;
  }

  bind(port, address, callback) {
    if (typeof address === "function") {
      callback = address;
      address = undefined;
    }
    if (typeof port === "object" && port !== null) {
      callback = typeof address === "function" ? address : callback;
      address = port.address;
      port = port.port;
    }
    const host =
      address !== undefined
        ? String(address)
        : this.type === "udp6"
        ? "::"
        : "0.0.0.0";
    native.bind(this._handle, host, Number(port) || 0);
    this._bound = true;
    const self = this;
    process.nextTick(function () {
      self.emit("listening");
      if (typeof callback === "function") {
        callback();
      }
    });
    this._startReceiving();
    return this;
  }

  _startReceiving() {
    if (this._receiving || this._closed) {
      return;
    }
    this._receiving = true;
    const self = this;
    (async function receiveLoop() {
      try {
        for (;;) {
          if (self._closed) {
            break;
          }
          const result = await native.recvFrom(self._handle, 65536);
          if (self._closed) {
            break;
          }
          if (result === null) {
            break;
          }
          const message = Buffer.from(result.data);
          const address = result.address || { address: "0.0.0.0", family: 4, port: 0 };
          self.emit("message", message, {
            address: address.address,
            family: address.family === 6 ? "IPv6" : "IPv4",
            port: address.port,
            size: message.length,
          });
        }
      } catch (error) {
        if (!self._closed) {
          self.emit("error", error);
        }
      } finally {
        self._receiving = false;
      }
    })();
  }

  send(message, offset, length, port, address, callback) {
    if (!this._bound) {
      /* Node implicitly binds an unbound UDP socket on first send. */
      this.bind(0);
    }
    if (this._connected && (port === undefined || typeof port === "function")) {
      callback = typeof port === "function"
        ? port
        : typeof offset === "function" ? offset : callback;
      const data = Buffer.isBuffer(message) ? message
        : Buffer.from(String(message));
      const self = this;
      try {
        const sent = native.sendTo(this._handle, data,
                                   this._remote.address, this._remote.port);
        if (typeof callback === "function") callback(null, sent);
      } catch (error) {
        if (typeof callback === "function") callback(error);
        else self.emit("error", error);
      }
      return;
    }
    let buffer;
    let targetPort;
    let targetAddress;
    let cb;
    if (typeof offset === "number" && typeof length === "number") {
      buffer = Buffer.from(message).subarray(offset, offset + length);
      targetPort = port;
      targetAddress = address;
      cb = callback;
    } else {
      buffer = Buffer.isBuffer(message) ? message : Buffer.from(String(message));
      targetPort = offset;
      targetAddress = length;
      cb = typeof port === "function" ? port : typeof address === "function" ? address : undefined;
      if (typeof length === "function") {
        cb = length;
      }
      if (typeof offset === "function") {
        cb = offset;
      }
      if (typeof targetAddress !== "string") {
        targetAddress = this.type === "udp6" ? "::1" : "127.0.0.1";
      }
    }
    const self = this;
    try {
      const sent = native.sendTo(this._handle, buffer, String(targetAddress), Number(targetPort));
      const bytes = typeof sent === "number" ? sent : buffer.length;
      if (typeof cb === "function") {
        process.nextTick(function () {
          cb(null, bytes);
        });
      }
    } catch (error) {
      if (typeof cb === "function") {
        process.nextTick(function () {
          cb(error);
        });
        return;
      }
      throw error;
    }
    return this;
  }

  address() {
    if (!this._bound) {
      return null;
    }
    return native.getsockname(this._handle);
  }

  close(callback) {
    if (!this._closed) {
      this._closed = true;
      native.close(this._handle);
      this.emit("close");
      if (typeof callback === "function") {
        process.nextTick(callback);
      }
    }
    return this;
  }

  setBroadcast(flag) {
    native.setBroadcast(this._handle, flag !== false);
    return this;
  }

  setTTL(ttl) {
    const value = Number(ttl);
    if (!Number.isInteger(value) || value < 1 || value > 255) {
      const error = new RangeError('TTL must be between 1 and 255');
      error.code = "ERR_SOCKET_BAD_PORT";
      throw error;
    }
    native.setTTL(this._handle, value);
    return this;
  }

  setMulticastTTL(ttl) {
    const value = Number(ttl);
    if (!Number.isInteger(value) || value < 1 || value > 255) {
      const error = new RangeError('multicast TTL must be between 1 and 255');
      error.code = "ERR_SOCKET_BAD_PORT";
      throw error;
    }
    native.setMulticastTTL(this._handle, value);
    return this;
  }

  setMulticastLoopback(flag) {
    native.setMulticastLoopback(this._handle, flag !== false);
    return this;
  }

  setMulticastInterface(interfaceAddress) {
    native.setMulticastInterface(this._handle,
                                 interfaceAddress === undefined ? "" : String(interfaceAddress));
    return this;
  }

  addMembership(multicastAddress, multicastInterface) {
    native.addMembership(this._handle, String(multicastAddress),
                         multicastInterface === undefined ? undefined
                                                          : String(multicastInterface));
    return this;
  }

  dropMembership(multicastAddress, multicastInterface) {
    native.dropMembership(this._handle, String(multicastAddress),
                          multicastInterface === undefined ? undefined
                                                           : String(multicastInterface));
    return this;
  }

  setRecvBufferSize(size) {
    native.setRecvBufferSize(this._handle, Number(size));
    return this;
  }

  getRecvBufferSize() {
    return native.getRecvBufferSize(this._handle);
  }

  setSendBufferSize(size) {
    native.setSendBufferSize(this._handle, Number(size));
    return this;
  }

  getSendBufferSize() {
    return native.getSendBufferSize(this._handle);
  }

  ref() {
    return this;
  }

  unref() {
    return this;
  }
}

function createSocket(options, listener) {
  if (typeof options === "string") {
    options = { type: options };
  }
  const socket = new Socket(options);
  if (typeof listener === "function") {
    socket.on("message", listener);
  }
  return socket;
}

module.exports = {
  Socket: Socket,
  createSocket: createSocket,
};
