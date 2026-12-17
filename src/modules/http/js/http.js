// node:http — HTTP/1.1 server on llhttp + net sockets.
//
// Implemented: Server, IncomingMessage, ServerResponse, createServer,
// STATUS_CODES, METHODS, keep-alive and pipelined request handling, chunked
// responses, request body delivery and 400 handling for malformed requests.
"use strict";

const net = require("node:net");
const { URL } = require("node:url");
const { Readable, Writable } = require("node:stream");
const { EventEmitter } = require("node:events");
const process = require("node:process");
const native = globalThis.__jsrt_http;

const STATUS_CODES = {
  100: "Continue",
  101: "Switching Protocols",
  200: "OK",
  201: "Created",
  202: "Accepted",
  204: "No Content",
  206: "Partial Content",
  301: "Moved Permanently",
  302: "Found",
  303: "See Other",
  304: "Not Modified",
  307: "Temporary Redirect",
  308: "Permanent Redirect",
  400: "Bad Request",
  401: "Unauthorized",
  403: "Forbidden",
  404: "Not Found",
  405: "Method Not Allowed",
  408: "Request Timeout",
  409: "Conflict",
  411: "Length Required",
  413: "Payload Too Large",
  415: "Unsupported Media Type",
  422: "Unprocessable Entity",
  429: "Too Many Requests",
  500: "Internal Server Error",
  501: "Not Implemented",
  502: "Bad Gateway",
  503: "Service Unavailable",
  504: "Gateway Timeout",
};

const METHODS = [
  "ACL", "BIND", "CHECKOUT", "CONNECT", "COPY", "DELETE", "GET", "HEAD",
  "LINK", "LOCK", "M-SEARCH", "MERGE", "MKACTIVITY", "MKCALENDAR", "MKCOL",
  "MOVE", "NOTIFY", "OPTIONS", "PATCH", "POST", "PROPFIND", "PROPPATCH",
  "PURGE", "PUT", "REBIND", "REPORT", "SEARCH", "SOURCE", "SUBSCRIBE", "TRACE",
  "UNBIND", "UNLINK", "UNLOCK", "UNSUBSCRIBE",
];

function headerValueText(value) {
  if (Array.isArray(value)) {
    return value.map((entry) => String(entry));
  }
  return String(value);
}

class IncomingMessage extends Readable {
  constructor(socket, request) {
    super();
    this.socket = socket;
    this.connection = socket;
    this.method = request.method;
    this.url = request.url;
    this.httpVersion = request.httpVersion;
    const parts = request.httpVersion.split(".");
    this.httpVersionMajor = Number(parts[0]);
    this.httpVersionMinor = Number(parts[1] || 0);
    this.complete = true;
    this.aborted = false;
    this.headers = {};
    this.headersDistinct = {};
    this.rawHeaders = [];
    const pairs = request.headers || [];
    for (let i = 0; i < pairs.length; i++) {
      const name = pairs[i][0];
      const value = pairs[i][1];
      this.rawHeaders.push(name, value);
      const key = name.toLowerCase();
      if (this.headersDistinct[key] === undefined) {
        this.headersDistinct[key] = [];
      }
      this.headersDistinct[key].push(value);
      if (key === "set-cookie") {
        if (this.headers[key] === undefined) {
          this.headers[key] = [];
        }
        this.headers[key].push(value);
      } else if (this.headers[key] === undefined) {
        this.headers[key] = value;
      } else {
        this.headers[key] = this.headers[key] + ", " + value;
      }
    }
    this.trailers = {};
    this.trailersDistinct = {};
    this.rawTrailers = [];
    const trailerPairs = request.trailers || [];
    for (let i = 0; i < trailerPairs.length; i++) {
      const name = trailerPairs[i][0];
      const value = trailerPairs[i][1];
      this.rawTrailers.push(name, value);
      const key = name.toLowerCase();
      if (this.trailers[key] === undefined) {
        this.trailers[key] = value;
      } else {
        this.trailers[key] = this.trailers[key] + ", " + value;
      }
    }
    this.keepAlive = request.keepAlive === true;
    this.body = request.body;
  }

  setTimeout(milliseconds, callback) {
    if (this.socket && typeof this.socket.setTimeout === "function") {
      this.socket.setTimeout(milliseconds, callback);
    }
    return this;
  }
}

class ServerResponse extends Writable {
  constructor(request, socket) {
    super();
    this.req = request;
    this.socket = socket;
    this.statusCode = 200;
    this.statusMessage = undefined;
    this.sendDate = true;
    this._headers = Object.create(null);
    this._headerNames = Object.create(null);
    this._headerSent = false;
    this._chunked = false;
    this._explicitWrites = false;
    this._trailers = null;
    this._keepAlive = request !== null && request.keepAlive === true;
    this.finished = false;
    this.headersSent = false;
    /* Next-style render pipelines await drain after every false return from
     * write(); a small highWaterMark causes them to stall on mobile-sized
     * responses. Use a generous buffer for server responses. */
    if (this._writableState !== undefined) {
      this._writableState.highWaterMark = 1024 * 1024;
    }
  }

  setHeader(name, value) {
    const text = String(name);
    if (!/^[!#$%&'*+.^_`|~0-9A-Za-z-]+$/.test(text)) {
      const error = new TypeError("Invalid header name");
      error.code = "ERR_INVALID_HTTP_TOKEN";
      throw error;
    }
    if (value === undefined) {
      const error = new TypeError("Invalid value for header " + text);
      error.code = "ERR_HTTP_INVALID_HEADER_VALUE";
      throw error;
    }
    const key = text.toLowerCase();
    this._headers[key] = value;
    this._headerNames[key] = text;
    return this;
  }

  getHeader(name) {
    return this._headers[String(name).toLowerCase()];
  }

  getHeaders() {
    const result = {};
    for (const key of Object.keys(this._headers)) {
      result[key] = this._headers[key];
    }
    return result;
  }

  setHeaders(headers) {
    if (headers instanceof Map) {
      for (const [name, value] of headers) {
        this.setHeader(name, value);
      }
      return this;
    }
    if (headers !== null && typeof headers === "object") {
      for (const name of Object.keys(headers)) {
        this.setHeader(name, headers[name]);
      }
    }
    return this;
  }

  getHeaderNames() {
    return Object.keys(this._headers);
  }

  getRawHeaderNames() {
    return Object.keys(this._headerNames).map((key) => this._headerNames[key]);
  }

  appendHeader(name, value) {
    const key = String(name).toLowerCase();
    if (this._headers[key] === undefined) {
      this.setHeader(name, value);
      return this;
    }
    const current = this._headers[key];
    this._headers[key] = Array.isArray(current)
      ? current.concat([value])
      : [current, value];
    this._headerNames[key] = String(name);
    return this;
  }

  hasHeader(name) {
    return this._headers[String(name).toLowerCase()] !== undefined;
  }

  removeHeader(name) {
    const key = String(name).toLowerCase();
    delete this._headers[key];
    delete this._headerNames[key];
  }

  assignSocket(socket) {
    if (this.socket !== null && this.socket !== undefined) {
      const error = new Error("Socket already assigned");
      error.code = "ERR_HTTP_SOCKET_ASSIGNED";
      throw error;
    }
    this.socket = socket;
    socket.on("close", () => this.emit("close"));
    return this;
  }

  detachSocket(socket) {
    if (socket !== undefined && socket !== this.socket) {
      return this;
    }
    if (this.socket !== null && this.socket !== undefined) {
      this.socket.removeAllListeners("close");
    }
    return this;
  }

  _implicitHeader() {
    this.writeHead(this.statusCode);
    return this;
  }

  writeHead(statusCode, statusMessage, headers) {
    this.statusCode = statusCode;
    if (typeof statusMessage === "string") {
      this.statusMessage = statusMessage;
    } else if (statusMessage !== null && typeof statusMessage === "object") {
      headers = statusMessage;
    }
    if (Array.isArray(headers)) {
      for (let i = 0; i + 1 < headers.length; i += 2) {
        this.setHeader(headers[i], headers[i + 1]);
      }
    } else if (headers instanceof Map) {
      for (const [name, value] of headers) {
        this.setHeader(name, value);
      }
    } else if (headers !== null && typeof headers === "object") {
      for (const key of Object.keys(headers)) {
        this.setHeader(key, headers[key]);
      }
    }
    return this;
  }

  _buildHeader() {
    const statusText =
      this.statusMessage !== undefined
        ? this.statusMessage
        : STATUS_CODES[this.statusCode] || "";
    let head = "HTTP/1.1 " + this.statusCode + " " + statusText + "\r\n";
    const keys = Object.keys(this._headers);
    if (this.sendDate && !this.hasHeader("date")) {
      head += "Date: " + new Date().toUTCString() + "\r\n";
    }
    const hasLength = keys.indexOf("content-length") !== -1;
    if (!hasLength && keys.indexOf("transfer-encoding") === -1) {
      this._chunked = true;
      this.setHeader("Transfer-Encoding", "chunked");
    } else if (keys.indexOf("transfer-encoding") !== -1) {
      this._chunked =
        String(this.getHeader("transfer-encoding")).toLowerCase() === "chunked";
    }
    if (!this.hasHeader("connection")) {
      this.setHeader("Connection", this._keepAlive ? "keep-alive" : "close");
    }
    for (const key of Object.keys(this._headers)) {
      const name = this._headerNames[key] || key;
      const values = headerValueText(this._headers[key]);
      if (Array.isArray(values)) {
        for (const value of values) {
          head += name + ": " + value + "\r\n";
        }
      } else {
        head += name + ": " + values + "\r\n";
      }
    }
    head += "\r\n";
    return head;
  }

  _sendHeader() {
    if (this._headerSent) {
      return;
    }
    /* Build the complete header, including implicit Transfer-Encoding and
     * Connection, before exposing headersSent. Frameworks and Node itself
     * ignore setHeader() once headersSent is true. */
    const text = this._buildHeader();
    this._headerSent = true;
    this.headersSent = true;
    this.socket.write(text);
  }

  flushHeaders() {
    /* Node's flushHeaders routes through writeHead so middleware wrapping
     * writeHead (e.g. on-headers/compression) can set implicit headers. */
    if (!this._headerSent && typeof this.writeHead === "function") {
      this.writeHead(this.statusCode);
    }
    this._sendHeader();
    return this;
  }

  writeProcessing() {
    if (!this._headerSent) {
      this.socket.write("HTTP/1.1 102 Processing\r\n\r\n");
    }
    return this;
  }

  writeContinue() {
    if (!this._headerSent) {
      this.socket.write("HTTP/1.1 100 Continue\r\n\r\n");
    }
    return this;
  }

  writeEarlyHints(hints) {
    if (this._headerSent || hints === null || typeof hints !== "object") {
      return;
    }
    const lines = [];
    for (const name of Object.keys(hints)) {
      const values = Array.isArray(hints[name]) ? hints[name] : [hints[name]];
      for (const value of values) {
        lines.push(name + ": " + String(value));
      }
    }
    if (lines.length > 0) {
      this.socket.write("HTTP/1.1 103 Early Hints\r\n" + lines.join("\r\n") + "\r\n\r\n");
    }
  }

  addTrailers(headers) {
    if (headers === null || typeof headers !== "object") {
      return;
    }
    if (this._trailers === null) {
      this._trailers = Object.create(null);
    }
    for (const name of Object.keys(headers)) {
      this._trailers[name] = headers[name];
    }
  }

  _write(chunk, encoding, callback) {
    this._sendHeader();
    const buffer = Buffer.isBuffer(chunk) ? chunk : Buffer.from(chunk);
    if (this._chunked) {
      const size = buffer.length.toString(16);
      this.socket.write(Buffer.concat([Buffer.from(size + "\r\n"), buffer, Buffer.from("\r\n")]), callback);
    } else {
      this.socket.write(buffer, callback);
    }
  }

  write(chunk, encoding, callback) {
    this._explicitWrites = true;
    return super.write(chunk, encoding, callback);
  }

  end(chunk, encoding, callback) {
    if (
      chunk !== undefined &&
      chunk !== null &&
      !this._headerSent &&
      !this._explicitWrites &&
      !this.hasHeader("content-length") &&
      !this.hasHeader("transfer-encoding")
    ) {
      const buffer =
        typeof chunk === "string"
          ? Buffer.from(chunk, typeof encoding === "string" ? encoding : "utf8")
          : chunk;
      this.setHeader("Content-Length", buffer.length);
    }
    /* Node flushes headers synchronously when end() is called. Capture the
     * status/headers here: frameworks may restore an earlier statusCode after
     * end() returns (Next restores originalStatus after a 304 response). */
    this._sendHeader();
    return super.end(chunk, encoding, callback);
  }

  _final(callback) {
    this._sendHeader();
    this.finished = true;
    if (this._chunked) {
      let trailerText = "";
      if (this._trailers !== null) {
        for (const name of Object.keys(this._trailers)) {
          const values = Array.isArray(this._trailers[name])
            ? this._trailers[name]
            : [this._trailers[name]];
          for (const value of values) {
            trailerText += name + ": " + String(value) + "\r\n";
          }
        }
      }
      this.socket.write("0\r\n" + trailerText + "\r\n", callback);
    } else {
      callback();
    }
  }
}

class Server extends EventEmitter {
  constructor(options, requestListener) {
    super();
    this.timeout = 0;
    this.requestTimeout = 300000;
    this.headersTimeout = 60000;
    this.keepAliveTimeout = 5000;
    this.maxHeadersCount = 2000;
    this.maxRequestsPerSocket = 0;
    if (typeof options === "function") {
      requestListener = options;
      options = {};
    }
    this._options = options || {};
    this._connections = new Set();
    this.keepAliveTimeout = 5000;
    this._server = typeof this._options.serverFactory === "function"
      ? this._options.serverFactory()
      : net.createServer();
    this._server.on("listening", () => this.emit("listening"));
    this._server.on("close", () => {
      this._listening = false;
      this.emit("close");
    });
    this._server.on("error", (error) => this.emit("error", error));
    this._server.on("connection", (socket) => this._onConnection(socket));
    if (typeof requestListener === "function") {
      this.on("request", requestListener);
    }
  }

  getConnections(callback) {
    process.nextTick(() => {
      callback(null, this._connections.size);
    });
  }

  closeAllConnections() {
    for (const state of this._connections) {
      if (state.socket !== null && state.socket !== undefined) {
        state.socket.destroy();
      }
    }
    this._connections.clear();
  }

  closeIdleConnections() {
    for (const state of this._connections) {
      if (!state.processing && !state.closed && state.socket !== null) {
        state.closed = true;
        state.socket.destroy();
      }
    }
  }

  listen() {
    this._listening = true;
    this._server.listen.apply(this._server, arguments);
    return this;
  }

  address() {
    return this._server.address();
  }

  close(callback) {
    this._accepting = false;
    this._listening = false;
    for (const state of this._connections) {
      if (state.idleTimer !== null) {
        clearTimeout(state.idleTimer);
        state.idleTimer = null;
      }
      if (!state.processing) {
        state.closed = true;
        native.destroyParser(state.parser);
        state.socket.destroy();
      } else {
        state.closeAfterResponse = true;
      }
    }
    this._server.close(callback);
    return this;
  }

  get listening() {
    return this._server.listening;
  }

  setTimeout(milliseconds, callback) {
    this.timeout = Number(milliseconds);
    if (typeof callback === "function") {
      this.once("timeout", callback);
    }
    return this;
  }

  _onConnection(socket) {
    this.emit("connection", socket);
    const state = {
      socket: socket,
      parser: native.createParser(),
      buffer: Buffer.alloc(0),
      processing: false,
      closed: false,
      closeAfterResponse: false,
      requests: 0,
      idleTimer: null,
      headersTimer: null,
    };
    this._connections.add(state);
    if (this.headersTimeout > 0) {
      state.headersTimer = setTimeout(() => {
        if (state.closed || state.processing || !this._listening) {
          return;
        }
        const body = "Request Timeout";
        state.closed = true;
        socket.end(
          "HTTP/1.1 408 Request Timeout\r\nConnection: close\r\n" +
          "Content-Type: text/plain\r\nContent-Length: " + body.length +
          "\r\n\r\n" + body
        );
      }, this.headersTimeout);
    }
    socket.on("data", (chunk) => {
      if (state.idleTimer !== null) {
        clearTimeout(state.idleTimer);
        state.idleTimer = null;
      }
      state.buffer = Buffer.concat([state.buffer, chunk]);
      this._process(state);
    });
    socket.on("error", () => {});
    socket.on("close", () => {
      state.closed = true;
      if (state.headersTimer !== null) {
        clearTimeout(state.headersTimer);
        state.headersTimer = null;
      }
      if (state.idleTimer !== null) {
        clearTimeout(state.idleTimer);
        state.idleTimer = null;
      }
      native.destroyParser(state.parser);
      this._connections.delete(state);
    });
    this._process(state);
  }

  _badRequest(state, message) {
    if (state.closed) {
      return;
    }
    state.closed = true;
    const body = "Bad Request";
    state.socket.end(
      "HTTP/1.1 400 Bad Request\r\nConnection: close\r\nContent-Type: text/plain\r\nContent-Length: " +
        body.length +
        "\r\n\r\n" +
        body
    );
    native.destroyParser(state.parser);
  }

  _process(state) {
    if (state.processing || state.closed || state.socket.destroyed) {
      return;
    }
    while (state.buffer.length > 0) {
      const result = native.feed(state.parser, state.buffer);
      if (result.error) {
        this._badRequest(state, result.message);
        return;
      }
      if (!result.done) {
        state.buffer = state.buffer.subarray(result.consumed || 0);
        return;
      }
      state.buffer = state.buffer.subarray(result.consumed || 0);
      state.processing = true;
      if (state.headersTimer !== null) {
        clearTimeout(state.headersTimer);
        state.headersTimer = null;
      }
      this._handleRequest(state, result);
      return;
    }
  }

  _handleRequest(state, parsed) {
    const request = new IncomingMessage(state.socket, parsed);
    if (parsed.upgrade === true) {
      state.processing = true;
      state.closed = true;
      this.emit("upgrade", request, state.socket, Buffer.from(state.buffer));
      return;
    }
    const response = new ServerResponse(request, state.socket);
    state.requests++;
    if (this.maxRequestsPerSocket > 0 &&
        state.requests >= this.maxRequestsPerSocket) {
      state.closeAfterResponse = true;
      response.setHeader("Connection", "close");
    }
    request.res = response;
    this.emit("request", request, response);

    const body = parsed.body;
    if (body && body.byteLength > 0) {
      request.push(Buffer.from(body));
    }
    request.push(null);

    const keepAlive = parsed.keepAlive === true;
    response.once("finish", () => {
      state.processing = false;
      if (!keepAlive || state.closeAfterResponse || !this._listening) {
        state.closed = true;
        state.socket.end();
        return;
      }
      const server = this;
      state.idleTimer = setTimeout(function () {
        state.idleTimer = null;
        if (!state.processing && !state.closed) {
          state.closed = true;
          state.socket.destroy();
        }
      }, this.keepAliveTimeout);
      process.nextTick(() => this._process(state));
    });
  }
}

function createServer(options, requestListener) {
  return new Server(options, requestListener);
}

/* ------------------------------------------------------------------------- */
/* Client (OkHttp via JNI)                                                   */
/* ------------------------------------------------------------------------- */

class ClientResponse extends Readable {
  constructor(result) {
    super();
    this.statusCode = result.statusCode;
    this.statusMessage = result.statusMessage;
    this.httpVersion = "1.1";
    this.httpVersionMajor = 1;
    this.httpVersionMinor = 1;
    this.headers = {};
    this.headersDistinct = {};
    this.rawHeaders = [];
    this.trailers = {};
    this.trailersDistinct = {};
    this.rawTrailers = [];
    this.socket = null;
    this.complete = true;
    const pairs = result.headers || [];
    const trailerPairs = result.trailers || [];
    for (let i = 0; i < trailerPairs.length; i++) {
      const name = trailerPairs[i][0];
      const value = trailerPairs[i][1];
      this.rawTrailers.push(name, value);
      const key = name.toLowerCase();
      if (this.trailers[key] === undefined) {
        this.trailers[key] = value;
      } else {
        this.trailers[key] += ", " + value;
      }
    }
    for (let i = 0; i < pairs.length; i++) {
      const name = pairs[i][0];
      const value = pairs[i][1];
      this.rawHeaders.push(name, value);
      const key = name.toLowerCase();
      if (this.headersDistinct[key] === undefined) {
        this.headersDistinct[key] = [];
      }
      this.headersDistinct[key].push(value);
      if (key === "set-cookie") {
        if (this.headers[key] === undefined) {
          this.headers[key] = [];
        }
        this.headers[key].push(value);
      } else if (this.headers[key] === undefined) {
        this.headers[key] = value;
      } else {
        this.headers[key] = this.headers[key] + ", " + value;
      }
    }
    const body = Buffer.from(result.body);
    const self = this;
    process.nextTick(function () {
      if (body.length > 0) {
        self.push(body);
      }
      self.push(null);
    });
  }

  setTimeout(milliseconds, callback) {
    if (typeof callback === "function") {
      this.once("timeout", callback);
    }
    if (milliseconds > 0 && this._request !== null && this._request !== undefined) {
      this._request.setTimeout(Number(milliseconds));
    }
    return this;
  }
}

function headerPairs(headers, hostHeader) {
  const pairs = [];
  let hasHost = false;
  if (Array.isArray(headers)) {
    for (let i = 0; i < headers.length; i++) {
      const pair = headers[i];
      if (!Array.isArray(pair)) {
        continue;
      }
      const name = String(pair[0]);
      if (name.toLowerCase() === "host") {
        hasHost = true;
      }
      pairs.push([name, String(pair[1])]);
    }
  } else if (headers !== null && typeof headers === "object") {
    const keys = Object.keys(headers);
    for (let i = 0; i < keys.length; i++) {
      const name = keys[i];
      if (name.toLowerCase() === "host") {
        hasHost = true;
      }
      const value = headers[name];
      if (Array.isArray(value)) {
        for (let j = 0; j < value.length; j++) {
          pairs.push([name, String(value[j])]);
        }
      } else {
        pairs.push([name, String(value)]);
      }
    }
  }
  if (!hasHost && hostHeader !== undefined) {
    pairs.push(["host", hostHeader]);
  }
  return pairs;
}

class ClientRequest extends Writable {
  constructor(input, options, callback) {
    super();
    if (typeof options === "function") {
      callback = options;
      options = undefined;
    }
    let opts = options !== null && typeof options === "object" ? Object.assign({}, options) : {};
    let url;
    if (typeof input === "string" || (input !== null && typeof input === "object" && typeof input.href === "string")) {
      url = new URL(typeof input === "string" ? input : input.href);
      this.method = String(opts.method || "GET").toUpperCase();
    } else {
      opts = Object.assign({}, input || {}, options || {});
      const protocol = opts.protocol || "http:";
      const hostname = opts.hostname || (opts.host ? String(opts.host).replace(/:\d+$/, "") : "localhost");
      const port = opts.port !== undefined ? String(opts.port) : "";
      const defaultPort = protocol === "https:" ? "443" : "80";
      const path = opts.path || "/";
      const authority = hostname + (port !== "" && port !== defaultPort ? ":" + port : "");
      url = new URL(protocol + "//" + authority + path);
      this.method = String(opts.method || "GET").toUpperCase();
    }
    this.protocol = url.protocol;
    this.hostname = url.hostname;
    this.port = url.port || (this.protocol === "https:" ? "443" : "80");
    this._signal = opts.signal !== undefined && opts.signal !== null
      ? opts.signal
      : undefined;
    this.path = url.pathname + url.search;
    this.host = url.host;
    this._url = url.href;
    this._insecure = opts.rejectUnauthorized === false;
    this._headerPairs = headerPairs(opts.headers, this.host);
    this._headersObject = Object.create(null);
    for (let i = 0; i < this._headerPairs.length; i++) {
      const name = this._headerPairs[i][0].toLowerCase();
      this._headersObject[name] = this._headerPairs[i][1];
    }
    this._chunks = [];
    this._sent = false;
    this.aborted = false;
    this.socket = null;
    this._timeout = 0;
    this._timeoutTimer = null;
    const self = this;
    this.once("finish", function () {
      self._send();
    });
    if (typeof callback === "function") {
      this.once("response", callback);
    }
  }

  setHeader(name, value) {
    this._headerPairs.push([String(name), String(value)]);
    this._headersObject[String(name).toLowerCase()] = String(value);
    return this;
  }

  getHeader(name) {
    return this._headersObject[String(name).toLowerCase()];
  }

  removeHeader(name) {
    const key = String(name).toLowerCase();
    delete this._headersObject[key];
    this._headerPairs = this._headerPairs.filter(function (pair) {
      return pair[0].toLowerCase() !== key;
    });
    return this;
  }

  hasHeader(name) {
    return this._headersObject[String(name).toLowerCase()] !== undefined;
  }

  getHeaders() {
    return Object.assign({}, this._headersObject);
  }

  getHeaderNames() {
    return Object.keys(this._headersObject);
  }

  _write(chunk, encoding, callback) {
    this._chunks.push(Buffer.isBuffer(chunk) ? chunk : Buffer.from(chunk, encoding));
    callback();
  }

  _final(callback) {
    callback();
  }

  _abortError() {
    const error = new Error("The operation was aborted");
    error.name = "AbortError";
    error.code = "ABORT_ERR";
    return error;
  }

  _send() {
    if (this._sent) {
      return;
    }
    this._sent = true;
    if (this._signal !== undefined) {
      if (this._signal.aborted) {
        process.nextTick(() => this.emit("error", this._abortError()));
        return;
      }
      const self = this;
      this._signal.addEventListener("abort", function () {
        if (self._responded) {
          return;
        }
        self.emit("error", self._abortError());
        self.destroy();
      }, { once: true });
    }
    const body = this._chunks.length > 0 ? Buffer.concat(this._chunks) : undefined;
    const self = this;
    native.request(this.method, this._url, this._headerPairs, body, this._insecure).then(
      function (result) {
        self._responded = true;
        const response = new ClientResponse(result);
        response._request = self;
        self.emit("response", response);
      },
      function (error) {
        self.emit("error", error);
      }
    );
  }

  setNoDelay(noDelay) {
    this._noDelay = noDelay !== false;
    return this;
  }

  setSocketKeepAlive(enable, initialDelay) {
    this._keepAlive = enable !== false;
    if (initialDelay !== undefined) {
      this._keepAliveMsecs = Number(initialDelay);
    }
    return this;
  }

  flushHeaders() {
    this._send();
    return this;
  }

  abort() {
    this.aborted = true;
    this.destroy();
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
}

class Agent {
  constructor(options) {
    this.options = options || {};
    this.maxSockets = this.options.maxSockets !== undefined
      ? Number(this.options.maxSockets)
      : Infinity;
    this.maxFreeSockets = this.options.maxFreeSockets !== undefined
      ? Number(this.options.maxFreeSockets)
      : 256;
    this.sockets = Object.create(null);
    this.freeSockets = Object.create(null);
    this.requests = Object.create(null);
  }

  destroy() {
    this.sockets = Object.create(null);
    this.freeSockets = Object.create(null);
    this.requests = Object.create(null);
  }
}

const globalAgent = new Agent();

function request() {
  const args = Array.prototype.slice.call(arguments);
  return new ClientRequest(args[0], args[1], typeof args[2] === "function" ? args[2] : typeof args[1] === "function" ? args[1] : undefined);
}

function get() {
  const req = request.apply(null, arguments);
  req.end();
  return req;
}

module.exports = {
  Server: Server,
  IncomingMessage: IncomingMessage,
  ServerResponse: ServerResponse,
  createServer: createServer,
  request: request,
  get: get,
  ClientRequest: ClientRequest,
  ClientResponse: ClientResponse,
  Agent: Agent,
  STATUS_CODES: STATUS_CODES,
  METHODS: METHODS,
  globalAgent: globalAgent,
};
