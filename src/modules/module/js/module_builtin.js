// node:module — module utilities for the CommonJS runtime.
"use strict";

const native = globalThis.__jsrt_native;

const BUILTIN_NAMES = [
  "assert",
  "assert/strict",
  "async_context",
  "async_hooks",
  "buffer",
  "child_process",
  "crypto",
  "dgram",
  "diagnostic_channel",
  "diagnostics_channel",
  "dns",
  "dns/promises",
  "domain",
  "events",
  "fs",
  "fs/promises",
  "http",
  "http2",
  "https",
  "inspector",
  "intl",
  "module",
  "napi",
  "net",
  "os",
  "path",
  "path/posix",
  "perf_hooks",
  "process",
  "punycode",
  "querystring",
  "readline",
  "sqlite",
  "stream",
  "stream/consumers",
  "stream/iter",
  "stream/promises",
  "stream/web",
  "string_decoder",
  "temporal",
  "timers",
  "timers/promises",
  "tls",
  "tty",
  "url",
  "util",
  "util/types",
  "v8",
  "vm",
  "wasm",
  "webcrypto",
  "worker_threads",
  "zlib",
];

const builtinModules = BUILTIN_NAMES.slice();

function isBuiltin(name) {
  const checker = globalThis.__jsrt_is_builtin;
  if (typeof checker === "function") {
    return checker(String(name));
  }
  return native.isBuiltin(String(name));
}

function notFound(request) {
  const error = new Error("Cannot find module '" + String(request) + "'");
  error.code = "MODULE_NOT_FOUND";
  return error;
}


function findSourceMap(path, error) {
  return undefined;
}

function setSourceMapsEnabled(enabled) {
  return undefined;
}

function canonicalizeParent(path) {
  let text = String(path);
  if (text.slice(0, 7) === "file://") {
    text = decodeURIComponent(text.slice(7));
  }
  return text.replace(/^\/data\/user\/[^/]+\//, "/data/data/");
}

function createRequire(filenameOrUrl) {
  let filename = canonicalizeParent(filenameOrUrl);
  function requireFrom(request) {
    const specifier = String(request);
    if (native.isBuiltin(specifier)) {
      return native.loadBuiltin(specifier);
    }
    const resolved = globalThis.__jsrt_esm_resolve(specifier, filename);
    if (resolved === null || resolved === undefined) {
      throw notFound(specifier);
    }
    return globalThis.__jsrt_esm_require(resolved);
  }
  requireFrom.resolve = function resolve(request) {
    const resolved = globalThis.__jsrt_esm_resolve(String(request), filename);
    if (resolved === null || resolved === undefined) {
      throw notFound(request);
    }
    return resolved;
  };
  requireFrom.cache = Object.create(null);
  requireFrom.main = undefined;
  return requireFrom;
}

class Module {
  constructor(id) {
    this.id = id === undefined ? "" : String(id);
    this.path = "";
    this.exports = {};
    this.filename = this.id;
    this.loaded = false;
    this.children = [];
    this.paths = [];
  }

  require(request) {
    return createRequire(this.filename)(request);
  }
}

function stripTypeScriptTypes(code, options) {
  const transform = require("node:module_transform");
  const filename = options !== null && options !== undefined &&
    typeof options.filename === "string"
    ? options.filename
    : "input.ts";
  return transform.stripTypes(String(code), filename);
}

function findPackageJSON(specifier, base) {
  const request = String(specifier);
  if (request.indexOf("node:") === 0 || request.indexOf("data:") === 0) {
    return undefined;
  }
  const fs = require("node:fs");
  const path = require("node:path");
  const start = base !== undefined && base !== null
    ? String(base)
    : process.cwd();
  let directory;
  if (request[0] === "." || request[0] === "/") {
    const resolved = path.resolve(start, request);
    try {
      directory = fs.statSync(resolved).isDirectory()
        ? resolved
        : path.dirname(resolved);
    } catch (ignored) {
      directory = path.dirname(resolved);
    }
  } else {
    const parts = request.split("/");
    const packageName = parts[0][0] === "@"
      ? parts.slice(0, 2).join("/")
      : parts[0];
    let current = path.resolve(start);
    for (;;) {
      const candidate = path.join(current, "node_modules", packageName,
                                  "package.json");
      if (fs.existsSync(candidate)) {
        return candidate;
      }
      const parent = path.dirname(current);
      if (parent === current) {
        return undefined;
      }
      current = parent;
    }
  }
  for (;;) {
    const candidate = path.join(directory, "package.json");
    if (fs.existsSync(candidate)) {
      return candidate;
    }
    const parent = path.dirname(directory);
    if (parent === directory) {
      return undefined;
    }
    directory = parent;
  }
}

function registerHooks(hooks) {
  if (hooks === null || typeof hooks !== "object") {
    const error = new TypeError('The "hooks" argument must be an object');
    error.code = "ERR_INVALID_ARG_TYPE";
    throw error;
  }
  const resolveHook = globalThis.__jsrt_module_register_resolve_hook;
  if (typeof resolveHook !== "function") {
    return;
  }
  const resolveCallback = typeof hooks.resolve === "function"
    ? hooks.resolve
    : typeof hooks.resolveHook === "function" ? hooks.resolveHook : null;
  if (resolveCallback !== null) {
    resolveHook(function (specifier, parentFilename) {
      const result = resolveCallback(
        String(specifier),
        { parentURL: parentFilename },
        function next(request) { return request; }
      );
      if (typeof result === "string") {
        return result;
      }
      if (result !== null && typeof result === "object") {
        if (typeof result.url === "string") {
          return result.url;
        }
        if (result.source !== undefined) {
          return {
            source: String(result.source),
            filename: String(result.url !== undefined ? result.url : specifier),
          };
        }
      }
      return undefined;
    });
  }
  if (typeof hooks.load === "function") {
    resolveHook(function (specifier) {
      const result = hooks.load(
        String(specifier),
        { format: "commonjs" },
        function next() { return undefined; }
      );
      if (result !== null && typeof result === "object" &&
          result.source !== undefined) {
        return {
          source: String(result.source),
          filename: String(result.url !== undefined ? result.url : specifier),
        };
      }
      return undefined;
    });
  }
}

function syncBuiltinESMExports() {
  return undefined;
}

Module.prototype.load = function load(id) {
  this.exports = this.require(id);
  this.loaded = true;
  return this.exports;
};

Module._nodeModulePaths = function _nodeModulePaths(from) {
  const path = require("node:path");
  const paths = [];
  let directory = path.resolve(String(from));
  for (;;) {
    if (path.basename(directory) !== "node_modules") {
      paths.push(path.join(directory, "node_modules"));
    }
    const parent = path.dirname(directory);
    if (parent === directory) {
      break;
    }
    directory = parent;
  }
  return paths;
};

Module._cache = Object.create(null);
Module._pathCache = Object.create(null);
Module._extensions = globalThis.__jsrt_module_extensions || {
  ".js": function () {},
};
Module._load = function _load(request, parent) {
  const base = parent !== null && parent !== undefined && parent.filename
    ? parent.filename
    : process.cwd() + "/index.js";
  const loaderLoad = globalThis.__jsrt_loader_load;
  if (typeof loaderLoad === "function") {
    return loaderLoad(String(request), String(base));
  }
  return createRequire(base)(request);
};
Module._load.defaultLoad = true;
Module._resolveFilename = function _resolveFilename(request, parent) {
  const base = parent !== null && parent !== undefined && parent.filename
    ? parent.filename
    : process.cwd() + "/index.js";
  const loaderResolve = globalThis.__jsrt_loader_resolve;
  if (typeof loaderResolve === "function") {
    return loaderResolve(String(request), String(base));
  }
  return createRequire(base).resolve(request);
};
Module._resolveFilename.defaultResolve = true;

Object.defineProperty(globalThis, "__jsrt_module_class", {
  value: Module,
  writable: false,
  enumerable: false,
  configurable: true,
});
Module.Module = Module;
Object.defineProperty(Module, "globalPaths", {
  configurable: true,
  enumerable: true,
  get: function () {
    const proc = require("node:process");
    return typeof proc.env.NODE_PATH === "string"
      ? proc.env.NODE_PATH.split(":").filter(function (entry) {
          return entry.length > 0;
        })
      : [];
  },
});
Module.builtinModules = builtinModules;
Module.isBuiltin = isBuiltin;
Module.createRequire = createRequire;
Module.findPackageJSON = findPackageJSON;

Module.register = function register(specifier, parentURL, options) {
  return Promise.resolve().then(function () {
    const from = parentURL === undefined || parentURL === null
      ? process.cwd() + "/index.js"
      : String(parentURL);
    const resolver = createRequire(from);
    const hookModule = resolver(String(specifier));
    const initialize = hookModule !== null && typeof hookModule === "object"
      ? hookModule.initialize
      : undefined;
    if (typeof initialize !== "function") {
      const error = new TypeError(
        "The hook module must export initialize()"
      );
      error.code = "ERR_INVALID_ARG_TYPE";
      throw error;
    }
    const hooks = {};
    initialize({
      resolve: function (callback) { hooks.resolve = callback; },
      load: function (callback) { hooks.load = callback; },
      registerHooks: registerHooks,
      data: options !== undefined && options !== null && "data" in options
        ? options.data
        : undefined,
    });
    registerHooks(hooks);
  });
};

Module.registerHooks = registerHooks;
Module.syncBuiltinESMExports = syncBuiltinESMExports;
Module.stripTypeScriptTypes = stripTypeScriptTypes;
Module.findSourceMap = findSourceMap;
Module.setSourceMapsEnabled = setSourceMapsEnabled;

module.exports = Module;
