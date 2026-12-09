// node:https — client side through OkHttp (TLS handled by the JVM).
"use strict";

const http = require("node:http");
const { URL } = require("node:url");

function forceHttps(input) {
  if (typeof input === "string" || (input !== null && typeof input === "object" && typeof input.href === "string")) {
    const url = new URL(typeof input === "string" ? input : input.href);
    url.protocol = "https:";
    return url.href;
  }
  const options = Object.assign({}, input || {});
  options.protocol = "https:";
  return options;
}

function request() {
  const args = Array.prototype.slice.call(arguments);
  args[0] = forceHttps(args[0]);
  return http.request.apply(http, args);
}

function get() {
  const req = request.apply(null, arguments);
  req.end();
  return req;
}

function createServer() {
  const error = new Error(
    "https.createServer is not supported: the runtime provides the HTTP server over llhttp only"
  );
  error.code = "ERR_METHOD_NOT_IMPLEMENTED";
  throw error;
}

module.exports = {
  request: request,
  get: get,
  createServer: createServer,
  Agent: http.Agent,
  globalAgent: undefined,
};
