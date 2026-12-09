// CommonJS module loader (Node.js-compatible subset).
//
// Loaded as QuickJS bytecode by the runtime core. All filesystem access goes
// through the hidden __jsrt_native primitives; builtin modules are registered
// by their subprojects into __jsrt_builtins before user code runs.
//
// Supported: relative/absolute requests, node_modules lookup, .js/.json
// extension probing, directory index, package.json "main", module cache,
// circular dependencies, require.resolve, require.cache, require.main,
// __filename/__dirname, shebang stripping.
// Not yet: ESM, TypeScript type stripping, wasm imports, symlink realpath,
// package "exports" maps.
(function installModuleLoader(native, builtins) {
  "use strict";

  const global = globalThis;
  const cache = Object.create(null);
  let mainModule = null;

  function makeError(code, message) {
    const error = new Error(message);
    error.code = code;
    return error;
  }

  function isAbsolute(path) {
    return path.length > 0 && path.charCodeAt(0) === 47;
  }

  function normalize(path) {
    const absolute = isAbsolute(path);
    const parts = path.split("/");
    const out = [];
    for (let i = 0; i < parts.length; i++) {
      const part = parts[i];
      if (part === "" || part === ".") {
        continue;
      }
      if (part === "..") {
        if (out.length > 0 && out[out.length - 1] !== "..") {
          out.pop();
        } else if (!absolute) {
          out.push("..");
        }
        continue;
      }
      out.push(part);
    }
    const joined = out.join("/");
    if (absolute) {
      return joined === "" ? "/" : "/" + joined;
    }
    return joined === "" ? "." : joined;
  }

  function join() {
    const parts = [];
    for (let i = 0; i < arguments.length; i++) {
      const part = arguments[i];
      if (part !== "" && part !== undefined && part !== null) {
        parts.push(String(part));
      }
    }
    return normalize(parts.join("/"));
  }

  function dirname(path) {
    const normalized = normalize(path);
    const index = normalized.lastIndexOf("/");
    if (index === -1) {
      return ".";
    }
    if (index === 0) {
      return "/";
    }
    return normalized.slice(0, index);
  }

  function isBuiltin(request) {
    if (Object.prototype.hasOwnProperty.call(builtins, request)) {
      return true;
    }
    if (request.length > 5 && request.slice(0, 5) === "node:") {
      return Object.prototype.hasOwnProperty.call(builtins, request.slice(5));
    }
    return Object.prototype.hasOwnProperty.call(builtins, "node:" + request);
  }

  function getBuiltin(request) {
    if (Object.prototype.hasOwnProperty.call(builtins, request)) {
      return builtins[request];
    }
    if (request.length > 5 && request.slice(0, 5) === "node:") {
      return builtins[request.slice(5)];
    }
    return builtins["node:" + request];
  }

  function loadAsFile(path) {
    if (native.statKind(path) === 1) {
      return path;
    }
    const extensions = [".js", ".json"];
    for (let i = 0; i < extensions.length; i++) {
      if (native.statKind(path + extensions[i]) === 1) {
        return path + extensions[i];
      }
    }
    return null;
  }

  function loadAsDirectory(path, depth) {
    if (depth > 8 || native.statKind(path) !== 2) {
      return null;
    }
    const packageJsonPath = join(path, "package.json");
    if (native.statKind(packageJsonPath) === 1) {
      const text = native.readFile(packageJsonPath);
      if (text !== null) {
        try {
          const pkg = JSON.parse(text);
          if (pkg && typeof pkg.main === "string" && pkg.main.length > 0) {
            const target = join(path, pkg.main);
            const found = loadAsFile(target) || loadAsDirectory(target, depth + 1);
            if (found !== null) {
              return found;
            }
          }
        } catch (ignored) {
          /* invalid package.json: fall back to index resolution */
        }
      }
    }
    return loadAsFile(join(path, "index"));
  }

  function notFound(request, parentFilename) {
    let message = "Cannot find module '" + request + "'";
    if (parentFilename !== null) {
      message += "\nRequire stack:\n- " + parentFilename;
    }
    return makeError("MODULE_NOT_FOUND", message);
  }

  function resolveRequest(request, parentFilename) {
    if (isBuiltin(request)) {
      return request;
    }
    if (isAbsolute(request) || request === "." || request === ".." ||
        request.slice(0, 2) === "./" || request.slice(0, 3) === "../") {
      const base = isAbsolute(request)
        ? request
        : join(dirname(parentFilename), request);
      const found = loadAsFile(base) || loadAsDirectory(base, 0);
      if (found === null) {
        throw notFound(request, parentFilename);
      }
      return found;
    }
    let directory = dirname(parentFilename);
    for (;;) {
      const candidate = join(directory, "node_modules", request);
      const found = loadAsFile(candidate) || loadAsDirectory(candidate, 0);
      if (found !== null) {
        return found;
      }
      const parent = dirname(directory);
      if (parent === directory) {
        break;
      }
      directory = parent;
    }
    throw notFound(request, parentFilename);
  }

  function readJsonModule(filename, parentFilename) {
    const text = native.readFile(filename);
    if (text === null) {
      throw notFound(filename, parentFilename);
    }
    try {
      return JSON.parse(text);
    } catch (error) {
      error.message = filename + ": " + error.message;
      throw error;
    }
  }

  function makeRequire(module) {
    function require(request) {
      if (typeof request !== "string") {
        throw makeError(
          "ERR_INVALID_ARG_TYPE",
          'The "id" argument must be of type string. Received ' + typeof request
        );
      }
      if (isBuiltin(request)) {
        return getBuiltin(request);
      }
      return loadModule(resolveRequest(request, module.filename), module);
    }
    require.resolve = function resolve(request) {
      if (typeof request !== "string") {
        throw makeError(
          "ERR_INVALID_ARG_TYPE",
          'The "request" argument must be of type string. Received ' +
            typeof request
        );
      }
      if (isBuiltin(request)) {
        return request;
      }
      return resolveRequest(request, module.filename);
    };
    require.cache = cache;
    require.main = mainModule;
    return require;
  }

  function executeModule(module) {
    const filename = module.filename;
    if (filename.slice(-5) === ".json") {
      module.exports = readJsonModule(
        filename,
        module.parent !== null ? module.parent.filename : null
      );
      module.loaded = true;
      return;
    }
    if (filename.slice(-5) === ".node" || filename.slice(-5) === ".wasm") {
      throw makeError(
        "ERR_UNKNOWN_FILE_EXTENSION",
        "module type not supported yet: " + filename
      );
    }
    const source = native.readFile(filename);
    if (source === null) {
      throw notFound(
        filename,
        module.parent !== null ? module.parent.filename : null
      );
    }
    const wrapper = native.compileModule(filename, source);
    const require = makeRequire(module);
    try {
      wrapper.call(
        module.exports,
        module.exports,
        require,
        module,
        filename,
        dirname(filename)
      );
    } catch (error) {
      delete cache[filename];
      throw error;
    }
    module.loaded = true;
    if (module.parent !== null) {
      module.parent.children.push(module);
    }
  }

  function createModule(filename, parent) {
    return {
      id: filename,
      filename: filename,
      exports: {},
      loaded: false,
      children: [],
      parent: parent,
      paths: [],
    };
  }

  function loadModule(filename, parent) {
    const cached = cache[filename];
    if (cached !== undefined) {
      return cached.exports;
    }
    const module = createModule(filename, parent);
    cache[filename] = module;
    executeModule(module);
    return module.exports;
  }

  function resolveEntry(filename) {
    const absolute = isAbsolute(filename) ? normalize(filename) : join(native.cwd(), filename);
    const resolved = loadAsFile(absolute) || loadAsDirectory(absolute, 0);
    if (resolved === null) {
      throw notFound(filename, null);
    }
    return resolved;
  }

  function loadMain(filename) {
    const resolved = resolveEntry(filename);
    const cached = cache[resolved];
    if (cached !== undefined) {
      return cached.exports;
    }
    const module = createModule(resolved, null);
    cache[resolved] = module;
    mainModule = module;
    executeModule(module);
    return module.exports;
  }

  Object.defineProperty(global, "__jsrt_module_load_main", {
    value: loadMain,
    writable: false,
    enumerable: false,
    configurable: true,
  });
  Object.defineProperty(global, "__jsrt_module_cache", {
    value: cache,
    writable: false,
    enumerable: false,
    configurable: true,
  });
})(globalThis.__jsrt_native, globalThis.__jsrt_builtins);
