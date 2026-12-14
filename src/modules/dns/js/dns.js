// node:dns — POSIX resolver backed by getaddrinfo/getnameinfo.
//
// lookup/lookupService/reverse run on the general 2-thread pool. resolve4 and
// resolve6 are approximated with getaddrinfo; record types that POSIX does not
// expose (MX/TXT/SRV/...) reject with an ENOSYS-style error. This platform
// difference is documented in the roadmap.
"use strict";

const native = globalThis.__jsrt_dns;

const NODATA = "ENODATA";
const FORMERR = "EFORMERR";
const SERVFAIL = "ESERVFAIL";
const NOTFOUND = "ENOTFOUND";
const NOTIMP = "ENOTIMP";
const REFUSED = "EREFUSED";
const BADQUERY = "EBADQUERY";
const BADNAME = "EBADNAME";
const TIMEOUT = "ETIMEOUT";
const EOF = "EOF";
const CANCELLED = "ECANCELLED";
const ADDRCONFIG = 32;
const V4MAPPED = 8;
const ALL = 16;

const promises = {};

function normalizeLookupOptions(options) {
  if (typeof options === "number") {
    return { family: options };
  }
  if (options === null || options === undefined) {
    return {};
  }
  if (typeof options === "object") {
    return options;
  }
  throw new TypeError('The "options" argument must be an object or a number');
}

function unsupported(operation) {
  const error = new Error(operation + " is not supported by the POSIX resolver");
  error.code = "ENOSYS";
  error.syscall = operation;
  return error;
}

let defaultResultOrder = "verbatim";

function setDefaultResultOrder(order) {
  const value = String(order);
  if (value !== "verbatim" && value !== "ipv4first" && value !== "ipv6first") {
    const error = new TypeError('The "order" argument must be one of: verbatim, ipv4first, ipv6first');
    error.code = "ERR_INVALID_ARG_VALUE";
    throw error;
  }
  defaultResultOrder = value;
}

function getDefaultResultOrder() {
  return defaultResultOrder;
}

function orderAddresses(addresses, order) {
  if (order === "verbatim") {
    return addresses;
  }
  const preferred = order === "ipv6first" ? 6 : 4;
  return addresses.slice().sort((left, right) => {
    if (left.family === right.family) {
      return 0;
    }
    return left.family === preferred ? -1 : 1;
  });
}

function applyLookupResult(addresses, options) {
  if (!Array.isArray(addresses) || addresses.length === 0) {
    const error = new Error("getaddrinfo ENOTFOUND");
    error.code = "ENOTFOUND";
    error.syscall = "getaddrinfo";
    if (options.hostname !== undefined) {
      error.hostname = options.hostname;
    }
    throw error;
  }
  if (options.all === true) {
    return addresses;
  }
  return addresses[0].address;
}

function lookup(hostname, options, callback) {
  if (typeof options === "function") {
    callback = options;
    options = {};
  }
  if (typeof callback !== "function") {
    throw new TypeError('The "callback" argument must be of type function');
  }
  if (typeof hostname !== "string") {
    throw new TypeError('The "hostname" argument must be of type string');
  }
  const opts = normalizeLookupOptions(options);
  const family = opts.family === 4 || opts.family === 6 ? opts.family : 0;
  const hints = typeof opts.hints === "number" ? opts.hints : 0;
  native.lookup(hostname, family, hints).then(
    (addresses) => {
      try {
        callback(null, applyLookupResult(addresses, Object.assign({ hostname: hostname }, opts)));
      } catch (error) {
        callback(error);
      }
    },
    (error) => callback(error)
  );
}

function lookupService(address, port, callback) {
  if (typeof callback !== "function") {
    throw new TypeError('The "callback" argument must be of type function');
  }
  native.lookupService(String(address), Number(port)).then(
    (result) => callback(null, result),
    (error) => callback(error)
  );
}

function reverse(address, callback) {
  if (typeof callback !== "function") {
    throw new TypeError('The "callback" argument must be of type function');
  }
  native.reverse(String(address)).then(
    (names) => callback(null, names),
    (error) => callback(error)
  );
}

function getServers() {
  return customServers !== null ? customServers.slice() : native.getServers();
}

let customServers = null;

function setServers(servers) {
  if (!Array.isArray(servers)) {
    throw new TypeError('The "servers" argument must be an array');
  }
  customServers = servers.slice();
}

promises.lookup = async function lookupPromise(hostname, options) {
  if (typeof hostname !== "string") {
    throw new TypeError('The "hostname" argument must be of type string');
  }
  const opts = normalizeLookupOptions(options);
  const family = opts.family === 4 || opts.family === 6 ? opts.family : 0;
  const hints = typeof opts.hints === "number" ? opts.hints : 0;
  const addresses = await native.lookup(hostname, family, hints);
  return applyLookupResult(addresses, Object.assign({ hostname: hostname }, opts));
};

promises.lookupService = async function lookupServicePromise(address, port) {
  return native.lookupService(String(address), Number(port));
};

promises.reverse = async function reversePromise(address) {
  return native.reverse(String(address));
};

function resolveFamily(hostname, family) {
  return native.lookup(hostname, family, 0).then(
    (addresses) => addresses.map((entry) => entry.address),
    (error) => {
      throw error;
    }
  );
}

function addressRecords(addresses, options) {
  if (options !== null && options !== undefined && options.ttl === true) {
    return addresses.map(function (address) {
      return { address: address, ttl: 0 };
    });
  }
  return addresses;
}

function resolve4(hostname, options, callback) {
  if (typeof options === "function") {
    callback = options;
    options = {};
  }
  if (typeof callback !== "function") {
    throw new TypeError('The "callback" argument must be of type function');
  }
  resolveFamily(hostname, 4).then(
    (addresses) => callback(null, addressRecords(addresses, options)), callback);
}

function resolve6(hostname, options, callback) {
  if (typeof options === "function") {
    callback = options;
    options = {};
  }
  if (typeof callback !== "function") {
    throw new TypeError('The "callback" argument must be of type function');
  }
  resolveFamily(hostname, 6).then(
    (addresses) => callback(null, addressRecords(addresses, options)), callback);
}

function makeUnsupported(name) {
  return function unsupportedRecord() {
    const callback = arguments[arguments.length - 1];
    const error = unsupported(name);
    if (typeof callback === "function") {
      callback(error);
      return;
    }
    throw error;
  };
}

function promiseUnsupported(name) {
  return function unsupportedRecordPromise() {
    return Promise.reject(unsupported(name));
  };
}

promises.resolve4 = async function resolve4Promise(hostname, options) {
  return addressRecords(await resolveFamily(hostname, 4), options);
};

promises.resolve6 = async function resolve6Promise(hostname, options) {
  return addressRecords(await resolveFamily(hostname, 6), options);
};


function withAsyncHook(type, callback) {
  const hooks = globalThis.__jsrt_async_hooks;
  if (!hooks || typeof callback !== "function") {
    return callback;
  }
  const id = hooks.init(type);
  return function () {
    hooks.before(id);
    try {
      return callback.apply(this, arguments);
    } finally {
      hooks.after(id);
      hooks.destroy(id);
    }
  };
}

function hookCallbackApi(fn) {
  return function () {
    const args = Array.prototype.slice.call(arguments);
    if (args.length > 0 && typeof args[args.length - 1] === "function") {
      args[args.length - 1] = withAsyncHook("DNSREQ", args[args.length - 1]);
    }
    return fn.apply(this, args);
  };
}

module.exports = {
  lookup: lookup,
  resolve: resolve,
  lookupService: lookupService,
  setDefaultResultOrder: setDefaultResultOrder,
  getDefaultResultOrder: getDefaultResultOrder,
  reverse: reverse,
  resolve4: resolve4,
  resolve6: resolve6,
  getServers: getServers,
  setServers: setServers,
  promises: promises,
  ADDRCONFIG: ADDRCONFIG,
  V4MAPPED: V4MAPPED,
  ALL: ALL,
  NODATA: NODATA,
  FORMERR: FORMERR,
  SERVFAIL: SERVFAIL,
  NOTFOUND: NOTFOUND,
  NOTIMP: NOTIMP,
  REFUSED: REFUSED,
  BADQUERY: BADQUERY,
  BADNAME: BADNAME,
  TIMEOUT: TIMEOUT,
  EOF: EOF,
  CANCELLED: CANCELLED,
};

const hookableCallbacks = ["lookup", "lookupService", "reverse", "resolve4", "resolve6"];
for (let i = 0; i < hookableCallbacks.length; i++) {
  const name = hookableCallbacks[i];
  if (typeof module.exports[name] === "function") {
    module.exports[name] = hookCallbackApi(module.exports[name]);
  }
}

class Resolver {
  constructor(options) {
    options = options || {};
    this._timeout = options.timeout;
    this._tries = options.tries;
    this._cancelled = false;
    this._servers = [];
  }

  _callback(operation, work, callback) {
    if (typeof callback !== "function") {
      throw new TypeError('The "callback" argument must be of type function');
    }
    const self = this;
    work.then(
      function (value) {
        if (self._cancelled) {
          const error = unsupported(operation);
          error.code = CANCELLED;
          callback(error);
          return;
        }
        callback(null, value);
      },
      function (error) {
        callback(error);
      }
    );
  }

  resolve4(hostname, options, callback) {
    if (typeof options === "function") {
      callback = options;
      options = {};
    }
    this._callback("resolve4",
                   resolveFamily(String(hostname), 4).then(
                     (addresses) => addressRecords(addresses, options)),
                   callback);
  }

  resolve6(hostname, options, callback) {
    if (typeof options === "function") {
      callback = options;
      options = {};
    }
    this._callback("resolve6",
                   resolveFamily(String(hostname), 6).then(
                     (addresses) => addressRecords(addresses, options)),
                   callback);
  }

  reverse(ip, callback) {
    this._callback("reverse", native.reverse(String(ip)), callback);
  }

  cancel() {
    this._cancelled = true;
  }

  setServers(servers) {
    this._servers = Array.isArray(servers) ? servers.map(String) : [];
  }

  getServers() {
    return this._servers.slice();
  }
}

for (const name of [
  "resolveAny",
  "resolveCaa",
  "resolveCname",
  "resolveMx",
  "resolveNaptr",
  "resolveNs",
  "resolvePtr",
  "resolveSoa",
  "resolveSrv",
  "resolveTxt",
]) {
  Resolver.prototype[name] = makeUnsupported(name);
}

class PromisesResolver {
  constructor(options) {
    this._resolver = new Resolver(options);
  }

  resolve4(hostname, options) {
    return resolveFamily(String(hostname), 4).then(
      (addresses) => addressRecords(addresses, options));
  }

  resolve6(hostname, options) {
    return resolveFamily(String(hostname), 6).then(
      (addresses) => addressRecords(addresses, options));
  }

  reverse(ip) {
    return native.reverse(String(ip));
  }

  cancel() {
    this._resolver.cancel();
  }

  setServers(servers) {
    this._resolver.setServers(servers);
  }

  getServers() {
    return this._resolver.getServers();
  }
}

for (const name of [
  "resolveAny",
  "resolveCaa",
  "resolveCname",
  "resolveMx",
  "resolveNaptr",
  "resolveNs",
  "resolvePtr",
  "resolveSoa",
  "resolveSrv",
  "resolveTxt",
]) {
  PromisesResolver.prototype[name] = promiseUnsupported(name);
}


function resolve(hostname, rrtype, callback) {
  if (typeof rrtype === "function") {
    callback = rrtype;
    rrtype = "A";
  }
  if (rrtype === undefined || rrtype === null || rrtype === "A") {
    return resolve4(hostname, callback);
  }
  if (rrtype === "AAAA") {
    return resolve6(hostname, callback);
  }
  const error = unsupported("resolve " + String(rrtype));
  if (typeof callback === "function") {
    process.nextTick(callback, error);
    return;
  }
  throw error;
}

promises.resolve = function resolvePromise(hostname, rrtype) {
  if (rrtype === undefined || rrtype === null || rrtype === "A") {
    return promises.resolve4(hostname);
  }
  if (rrtype === "AAAA") {
    return promises.resolve6(hostname);
  }
  return Promise.reject(unsupported("resolve " + String(rrtype)));
};

module.exports.Resolver = Resolver;
promises.Resolver = PromisesResolver;
promises.setServers = function promisesSetServers(servers) {
  return setServers(servers);
};
promises.getServers = function promisesGetServers() {
  return getServers();
};
promises.setDefaultResultOrder = function promisesSetDefaultResultOrder(order) {
  return setDefaultResultOrder(order);
};
promises.getDefaultResultOrder = function promisesGetDefaultResultOrder() {
  return getDefaultResultOrder();
};

for (const name of [
  "resolveAny",
  "resolveCaa",
  "resolveCname",
  "resolveMx",
  "resolveNaptr",
  "resolveNs",
  "resolvePtr",
  "resolveSoa",
  "resolveSrv",
  "resolveTxt",
]) {
  module.exports[name] = makeUnsupported(name);
  promises[name] = promiseUnsupported(name);
}
