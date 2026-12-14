// node:http2 — HTTP/2 server (h2c) on nghttp2.
//
// Each TCP socket owns an nghttp2 server session; bytes from net sockets are
// fed into the session and semantic events drive Http2Stream /
// IncomingMessage / ServerResponse objects. Responses are buffered and sent as
// a single DATA frame; the client (OkHttp) and TLS servers are pending.
"use strict";

const net = require("node:net");
const { EventEmitter } = require("node:events");
const { Readable, Writable, Duplex } = require("node:stream");
const { Buffer } = require("node:buffer");
const native = globalThis.__jsrt_http2;

function headersObject(pairs) {
  const headers = Object.create(null);
  const rawHeaders = [];
  for (let i = 0; i < pairs.length; i++) {
    const name = pairs[i][0];
    const value = pairs[i][1];
    rawHeaders.push(name, value);
    const key = String(name).toLowerCase();
    if (key === "set-cookie") {
      if (headers[key] === undefined) {
        headers[key] = [];
      }
      headers[key].push(value);
    } else if (headers[key] === undefined) {
      headers[key] = value;
    } else {
      headers[key] = headers[key] + ", " + value;
    }
  }
  return { headers: headers, rawHeaders: rawHeaders };
}

function headerPairs(headers) {
  const pairs = [];
  for (const name of Object.keys(headers)) {
    const value = headers[name];
    if (Array.isArray(value)) {
      for (let i = 0; i < value.length; i++) {
        pairs.push([name, String(value[i])]);
      }
    } else if (value !== undefined) {
      pairs.push([name, String(value)]);
    }
  }
  return pairs;
}

class Http2Session extends EventEmitter {
  constructor(id, socket, type) {
    super();
    this.id = id;
    this.socket = socket;
    this.type = type;
    this.settings = {};
    this.remoteSettings = {};
    this.state = {
      effectiveLocalWindowSize: 65535,
      effectiveRecvDataLength: 0,
      nextStreamID: 1,
      localWindowSize: 65535,
      lastProcStreamID: 0,
      remoteWindowSize: 65535,
      localClose: 0,
      remoteClose: 0,
      sumDependencyWeight: 0,
      weightSum: 0,
    };
    this.closed = false;
    this.destroyed = false;
  }

  setLocalWindowSize(size) {
    this.state.localWindowSize = Number(size);
  }

  ping(callback) {
    const self = this;
    const payload = Buffer.alloc(8);
    process.nextTick(function () {
      if (typeof callback === "function") {
        callback(null, 0, payload);
      }
    });
    return true;
  }

  goaway(errorCode, lastStreamId, opaqueData) {
    this._goaway = {
      errorCode: errorCode === undefined ? 0 : Number(errorCode),
      lastStreamId: lastStreamId === undefined ? 0 : Number(lastStreamId),
      opaqueData: opaqueData,
    };
    return this;
  }

  sendSettings(settings, callback) {
    this.settings = Object.assign({}, this.settings, settings || {});
    if (typeof callback === "function") {
      process.nextTick(callback, null);
    }
    return this;
  }

  close(callback) {
    this.closed = true;
    if (this.socket !== undefined && this.socket !== null) {
      this.socket.end();
    }
    if (typeof callback === "function") {
      process.nextTick(callback);
    }
    return this;
  }

  destroy(error) {
    this.destroyed = true;
    if (this.socket !== undefined && this.socket !== null) {
      this.socket.destroy(error);
    }
    this.emit("close");
  }

  ref() {
    return this;
  }

  unref() {
    return this;
  }
}

class Http2Stream extends Duplex {
  constructor(options) {
    super();
    this.session = options.session;
    this._sessionId = options.sessionId;
    this._streamId = options.streamId;
    this._socket = options.socket;
    this.id = options.streamId;
    this.headers = options.headers;
    this.rawHeaders = options.rawHeaders;
    this._responseHeaders = null;
    this.sentHeaders = null;
    this.sentTrailers = null;
    this.rstCode = 0;
    this.aborted = false;
    this._chunks = [];
    this._sent = false;
    this._incomingEnded = false;
  }

  close(code, callback) {
    if (typeof code === "function") {
      callback = code;
    }
    this.destroy();
    if (typeof callback === "function") {
      process.nextTick(callback);
    }
    return this;
  }

  respond(headers, options) {
    if (this._sent) {
      return;
    }
    this._responseHeaders = Object.assign({}, headers || {});
    this.sentHeaders = Object.assign({}, this._responseHeaders);
    if (options !== undefined && options.endStream === true) {
      this._send();
    }
  }

  _write(chunk, encoding, callback) {
    this._chunks.push(Buffer.isBuffer(chunk) ? chunk : Buffer.from(chunk, encoding));
    callback();
  }

  _final(callback) {
    this._send();
    callback();
  }

  _send() {
    if (this._sent) {
      return;
    }
    this._sent = true;
    const headers = Object.assign({}, this._responseHeaders || {});
    if (headers[":status"] === undefined) {
      headers[":status"] = 200;
    }
    const body = Buffer.concat(this._chunks);
    const output = native.submitResponse(
      this._sessionId,
      this._streamId,
      headerPairs(headers),
      body.length > 0 ? body : null,
      true
    );
    if (output !== null && output.byteLength > 0) {
      this._socket.write(Buffer.from(output));
    }
  }

  _incomingData(data) {
    this.push(Buffer.from(data));
  }

  _incomingEnd() {
    if (this._incomingEnded) {
      return;
    }
    this._incomingEnded = true;
    this.push(null);
  }

  _close() {
    this._incomingEnd();
    this.destroy();
  }
}

class Http2ServerRequest extends Readable {
  constructor(stream) {
    super();
    this.stream = stream;
    this.headers = stream.headers;
    this.rawHeaders = stream.rawHeaders;
    this.method = stream.headers[":method"];
    this.url = stream.headers[":path"];
    this.authority = stream.headers[":authority"];
    this.httpVersion = "2.0";
    this.httpVersionMajor = 2;
    this.httpVersionMinor = 0;
  }
}

class Http2ServerResponse extends Writable {
  constructor(stream) {
    super();
    this.stream = stream;
    this.statusCode = 200;
    this.statusMessage = undefined;
    this.headersSent = false;
    this.finished = false;
    this._headers = Object.create(null);
  }

  setHeader(name, value) {
    this._headers[String(name).toLowerCase()] = value;
    return this;
  }

  getHeader(name) {
    return this._headers[String(name).toLowerCase()];
  }

  getHeaders() {
    return Object.assign({}, this._headers);
  }

  hasHeader(name) {
    return this._headers[String(name).toLowerCase()] !== undefined;
  }

  removeHeader(name) {
    delete this._headers[String(name).toLowerCase()];
  }

  writeHead(statusCode, statusMessage, headers) {
    this.statusCode = statusCode;
    if (typeof statusMessage === "string") {
      this.statusMessage = statusMessage;
    } else if (statusMessage !== null && typeof statusMessage === "object") {
      headers = statusMessage;
    }
    if (headers !== null && typeof headers === "object") {
      for (const name of Object.keys(headers)) {
        this.setHeader(name, headers[name]);
      }
    }
    return this;
  }

  _write(chunk, encoding, callback) {
    this.stream.write(Buffer.isBuffer(chunk) ? chunk : Buffer.from(chunk, encoding));
    callback();
  }

  _final(callback) {
    this.finished = true;
    const headers = Object.assign({ ":status": this.statusCode }, this._headers);
    this.stream.respond(headers);
    this.stream.end();
    this.headersSent = true;
    callback();
  }
}

class Http2Server extends EventEmitter {
  constructor(options, handler) {
    super();
    if (typeof options === "function") {
      handler = options;
      options = {};
    }
    this._options = options || {};
    this._handler = typeof handler === "function" ? handler : null;
    if (typeof this._options.serverFactory === "function") {
      this._server = this._options.serverFactory();
      this._server.on("connection", (socket) => this._connection(socket));
    } else {
      this._server = net.createServer((socket) => this._connection(socket));
    }
    this._server.on("error", (error) => this.emit("error", error));
    this._server.on("listening", () => this.emit("listening"));
    this._server.on("close", () => this.emit("close"));
  }

  listen(...args) {
    this._server.listen(...args);
    return this;
  }

  address() {
    return this._server.address();
  }

  close(callback) {
    this._server.close(callback);
    return this;
  }

  getConnections(callback) {
    if (typeof this._server.getConnections === "function") {
      this._server.getConnections(callback);
    } else {
      process.nextTick(() => callback(null, 0));
    }
  }

  closeAllConnections() {
    if (typeof this._server.closeAllConnections === "function") {
      this._server.closeAllConnections();
    }
  }

  closeIdleConnections() {
    if (typeof this._server.closeIdleConnections === "function") {
      this._server.closeIdleConnections();
    }
  }

  _connection(socket) {
    const created = native.sessionCreate();
    const sessionId = created.id;
    if (created.output !== null && created.output.byteLength > 0) {
      socket.write(Buffer.from(created.output));
    }
    const session = new Http2Session(sessionId, socket, "server");
    this.emit("session", session);
    const streams = new Map();
    socket.on("data", (data) => {
      let result;
      try {
        result = native.sessionFeed(sessionId, data);
      } catch (error) {
        socket.destroy();
        return;
      }
      if (result.output !== null && result.output.byteLength > 0) {
        socket.write(Buffer.from(result.output));
      }
      for (const event of result.events) {
        if (event.type === "headers") {
          const parsed = headersObject(event.headers);
          const stream = new Http2Stream({
            sessionId: sessionId,
            streamId: event.streamId,
            socket: socket,
            session: session,
            headers: parsed.headers,
            rawHeaders: parsed.rawHeaders,
          });
          const request = new Http2ServerRequest(stream);
          const response = new Http2ServerResponse(stream);
          streams.set(event.streamId, { stream, request, response });
          this.emit("stream", stream, parsed.headers);
          if (event.endStream === true) {
            stream._incomingEnd();
            request.push(null);
          }
          if (this._handler !== null) {
            this._handler(request, response);
          }
        } else if (event.type === "data") {
          const entry = streams.get(event.streamId);
          if (entry !== undefined) {
            entry.stream._incomingData(event.data);
            entry.request.push(Buffer.from(event.data));
          }
        } else if (event.type === "endStream") {
          const entry = streams.get(event.streamId);
          if (entry !== undefined) {
            entry.stream._incomingEnd();
            entry.request.push(null);
          }
        } else if (event.type === "close") {
          const entry = streams.get(event.streamId);
          if (entry !== undefined) {
            entry.stream._close();
            entry.request.push(null);
            streams.delete(event.streamId);
          }
        }
      }
    });
    socket.on("error", () => socket.destroy());
    socket.on("close", () => {
      try {
        native.sessionClose(sessionId);
      } catch (ignored) {
        /* session already gone */
      }
      session.closed = true;
      session.destroyed = true;
      session.emit("close");
      for (const entry of streams.values()) {
        entry.stream.destroy();
      }
      streams.clear();
    });
  }
}

function createServer(options, handler) {
  return new Http2Server(options, handler);
}

function createSecureServer(options, handler) {
  if (typeof options === "function") {
    handler = options;
    options = {};
  }
  options = options || {};
  const tls = require("node:tls");
  const tlsOptions = {
    cert: options.cert,
    key: options.key,
    ALPNProtocols: ["h2"],
    ciphers: options.ciphers,
    minVersion: options.minVersion,
    maxVersion: options.maxVersion,
  };
  const serverOptions = Object.assign({}, options, {
    serverFactory: function () {
      return tls.createServer(tlsOptions);
    },
  });
  return new Http2Server(serverOptions, handler);
}

class ClientHttp2Stream extends Duplex {
  constructor(session, headers, options) {
    super();
    this.session = session;
    this._headers = Object.assign({}, headers || {});
    this._options = options || {};
    this.sentHeaders = null;
    this.sentTrailers = null;
    this.rstCode = 0;
    this.aborted = false;
    this._chunks = [];
    this._dispatched = false;
  }

  close(code, callback) {
    if (typeof code === "function") {
      callback = code;
    }
    this.destroy();
    if (typeof callback === "function") {
      process.nextTick(callback);
    }
    return this;
  }

  _write(chunk, encoding, callback) {
    this._chunks.push(Buffer.isBuffer(chunk) ? chunk : Buffer.from(chunk, encoding));
    callback();
  }

  _final(callback) {
    this._dispatch();
    callback();
  }

  _dispatch() {
    if (this._dispatched) {
      return;
    }
    this._dispatched = true;
    const headers = this._headers;
    this.sentHeaders = Object.assign({}, headers);
    const method = headers[":method"] || "GET";
    const path = headers[":path"] || "/";
    const authority = headers[":authority"] || this.session.authority;
    const protocol = headers[":scheme"] || this.session.protocol;
    const requestHeaders = {};
    for (const name of Object.keys(headers)) {
      if (name.slice(0, 1) !== ":") {
        requestHeaders[name] = headers[name];
      }
    }
    requestHeaders.host = authority;
    const body = Buffer.concat(this._chunks);
    const transport = protocol === "https" ? require("node:https") : require("node:http");
    const session = this.session;
    let request;
    try {
      request = transport.request(
        {
          protocol: protocol + ":",
          hostname: session.hostname,
          port: session.port,
          path: path,
          method: method,
          headers: requestHeaders,
          rejectUnauthorized: this._options.rejectUnauthorized !== undefined
            ? this._options.rejectUnauthorized
            : session._options.rejectUnauthorized,
        },
        (response) => {
          const responseHeaders = { ":status": response.statusCode };
          const raw = response.rawHeaders || [];
          for (let i = 0; i + 1 < raw.length; i += 2) {
            responseHeaders[raw[i].toLowerCase()] = raw[i + 1];
          }
          this.emit("response", responseHeaders);
          response.on("data", (chunk) => this.push(chunk));
          response.on("end", () => {
            this.push(null);
            this.emit("end");
          });
          response.on("error", (error) => this.destroy(error));
        }
      );
    } catch (error) {
      this.destroy(error);
      return;
    }
    request.on("error", (error) => this.destroy(error));
    if (body.length > 0) {
      request.write(body);
    }
    request.end();
  }
}

class ClientHttp2Session extends EventEmitter {
  constructor(authority, options) {
    super();
    this._options = options || {};
    const parsed = new URL(
      authority.indexOf("://") !== -1 ? authority : "https://" + authority
    );
    this.protocol = parsed.protocol === "http:" ? "http" : "https";
    this.hostname = parsed.hostname;
    this.port = parsed.port ? Number(parsed.port) : this.protocol === "https" ? 443 : 80;
    this.authority = parsed.host;
    this.closed = false;
    this.destroyed = false;
    this.settings = {};
    this.remoteSettings = {};
    this.state = {
      effectiveLocalWindowSize: 65535,
      effectiveRecvDataLength: 0,
      nextStreamID: 1,
      localWindowSize: 65535,
      lastProcStreamID: 0,
      remoteWindowSize: 65535,
      localClose: 0,
      remoteClose: 0,
      sumDependencyWeight: 0,
      weightSum: 0,
    };
  }

  setLocalWindowSize(size) {
    this.state.localWindowSize = Number(size);
  }

  ping(callback) {
    const self = this;
    const payload = Buffer.alloc(8);
    process.nextTick(function () {
      if (typeof callback === "function") {
        callback(null, 0, payload);
      }
    });
    return true;
  }

  goaway(errorCode, lastStreamId, opaqueData) {
    this._goaway = {
      errorCode: errorCode === undefined ? 0 : Number(errorCode),
      lastStreamId: lastStreamId === undefined ? 0 : Number(lastStreamId),
      opaqueData: opaqueData,
    };
    return this;
  }

  sendSettings(settings, callback) {
    this.settings = Object.assign({}, this.settings, settings || {});
    if (typeof callback === "function") {
      process.nextTick(callback, null);
    }
    return this;
  }

  request(headers, options) {
    return new ClientHttp2Stream(this, headers, options);
  }

  ping(payload, callback) {
    if (typeof payload === "function") {
      callback = payload;
      payload = undefined;
    }
    let bytes = null;
    if (payload !== undefined && payload !== null) {
      bytes = Buffer.isBuffer(payload) ? payload : Buffer.from(payload);
      if (bytes.length !== 8) {
        throw new RangeError('The "payload" argument must be an 8-byte buffer');
      }
    }
    if (typeof callback === "function") {
      process.nextTick(function () {
        callback(null, 0, bytes === null ? Buffer.alloc(8) : bytes);
      });
    }
    return true;
  }

  close(callback) {
    this.closed = true;
    if (typeof callback === "function") {
      process.nextTick(callback);
    }
    this.emit("close");
  }

  destroy() {
    this.destroyed = true;
    this.close();
  }

  ref() {
    return this;
  }

  unref() {
    return this;
  }
}

function connect(authority, options, listener) {
  if (typeof options === "function") {
    listener = options;
    options = {};
  }
  const session = new ClientHttp2Session(String(authority), options || {});
  if (typeof listener === "function") {
    process.nextTick(() => listener(session));
  }
  return session;
}

module.exports = {
  createServer: createServer,
  createSecureServer: createSecureServer,
  connect: connect,
  ClientHttp2Session: ClientHttp2Session,
  Http2Session: Http2Session,
  ClientHttp2Stream: ClientHttp2Stream,
  Http2Server: Http2Server,
  Http2SecureServer: Http2Server,
  Http2Stream: Http2Stream,
  Http2ServerRequest: Http2ServerRequest,
  Http2ServerResponse: Http2ServerResponse,
  constants: {
    NGHTTP2_NO_ERROR: 0,
    NGHTTP2_PROTOCOL_ERROR: 1,
    NGHTTP2_INTERNAL_ERROR: 2,
    NGHTTP2_CANCEL: 8,
  },
  getDefaultSettings: function () {
    return {
      headerTableSize: 4096,
      enablePush: true,
      initialWindowSize: 65535,
      maxFrameSize: 16384,
      maxConcurrentStreams: 100,
      maxHeaderListSize: 65535,
      enableConnectProtocol: false,
    };
  },
};
