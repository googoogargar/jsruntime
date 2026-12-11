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

function createServer(options, listener) {
  options = options || {};
  const tls = require("node:tls");
  const tlsOptions = {
    cert: options.cert,
    key: options.key,
    ciphers: options.ciphers,
    minVersion: options.minVersion,
    maxVersion: options.maxVersion,
  };
  const httpOptions = Object.assign({}, options, {
    serverFactory: function () {
      return tls.createServer(tlsOptions);
    },
  });
  return new http.Server(httpOptions, listener);
}

module.exports = {
  request: request,
  get: get,
  createServer: createServer,
  Server: http.Server,
  Agent: http.Agent,
  globalAgent: http.globalAgent,
};
