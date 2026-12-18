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
// Not yet: ESM, TypeScript type stripping, wasm imports,
// package "exports" maps.
(function installModuleLoader(native) {
  "use strict";

Object.defineProperty(globalThis, "__jsrt_esm_builtin", {
  value: function (name) {
    return native.loadBuiltin(name);
  },
  writable: false,
  configurable: true,
  enumerable: false,
});
Object.defineProperty(globalThis, "__jsrt_esm_transform", {
  value: function (source, filename) {
    return require("node:module_transform").stripTypes(source, filename);
  },
  writable: false,
  configurable: true,
  enumerable: false,
});

  const global = globalThis;
  const cache = Object.create(null);
  let mainModule = null;

  const requireExtensions = Object.create(null);
  function defaultExtensionHandler() {}
  defaultExtensionHandler.defaultHandler = true;
  requireExtensions[".js"] = defaultExtensionHandler;
  requireExtensions[".json"] = defaultExtensionHandler;
  requireExtensions[".node"] = defaultExtensionHandler;
  Object.defineProperty(globalThis, "__jsrt_module_extensions", {
    value: requireExtensions,
    writable: false,
    enumerable: false,
    configurable: true,
  });

  const builtinAliases = {
    "assert/strict": { module: "assert", property: "strict" },
    "dns/promises": { module: "dns", property: "promises" },
    "path/posix": { module: "path", property: "posix" },
    "timers/promises": { module: "timers", property: "promises" },
    "util/types": { module: "util", property: "types" },
  };

  function builtinAlias(name) {
    const text = String(name);
    const key = text.indexOf("node:") === 0 ? text.slice(5) : text;
    return builtinAliases[key];
  }

  const builtinTransformRegistry = Object.create(null);
  const resolveTransformRegistry = [];
  const transformedBuiltinCache = Object.create(null);

  function normalizeBuiltinKey(name) {
    const text = String(name);
    return text.indexOf("node:") === 0 ? text.slice(5) : text;
  }

  function applyBuiltinTransforms(name, exportsValue) {
    const key = normalizeBuiltinKey(name);
    const transforms = builtinTransformRegistry[key];
    if (transforms === undefined) {
      return exportsValue;
    }
    let value = exportsValue;
    for (let i = 0; i < transforms.length; i++) {
      const next = transforms[i](value, name);
      if (next !== undefined) {
        value = next;
      }
    }
    return value;
  }

  function getTransformedBuiltin(name) {
    const key = normalizeBuiltinKey(name);
    if (Object.prototype.hasOwnProperty.call(transformedBuiltinCache, key)) {
      return transformedBuiltinCache[key];
    }
    const value = applyBuiltinTransforms(name, native.loadBuiltin(name));
    transformedBuiltinCache[key] = value;
    return value;
  }

  function applyResolveTransforms(specifier, parentFilename) {
    let value = String(specifier);
    for (let i = 0; i < resolveTransformRegistry.length; i++) {
      const next = resolveTransformRegistry[i](value, parentFilename);
      if (next !== null && typeof next === "object" &&
          typeof next.source === "string") {
        return {
          source: next.source,
          filename: next.filename !== undefined
            ? String(next.filename)
            : "virtual:" + String(specifier),
        };
      }
      if (typeof next === "string" && next.length > 0 && next !== value) {
        value = next;
      }
    }
    return value;
  }

  function registerBuiltinTransform(name, callback) {
    if (typeof callback !== "function") {
      throw new TypeError('The "callback" argument must be a function');
    }
    const text = String(name);
    if (text === "*" || text.indexOf("resolve:") === 0) {
      resolveTransformRegistry.push(callback);
      return;
    }
    const key = normalizeBuiltinKey(text);
    if (builtinTransformRegistry[key] === undefined) {
      builtinTransformRegistry[key] = [];
    }
    builtinTransformRegistry[key].push(callback);
    delete transformedBuiltinCache[key];
  }

  function beginTransformPhase() {
    global.__jsrt_transform_phase = true;
    Object.defineProperty(global, "__transformBuiltin", {
      value: registerBuiltinTransform,
      writable: false,
      enumerable: false,
      configurable: true,
    });
  }

  function endTransformPhase() {
    global.__jsrt_transform_phase = false;
    delete global.__transformBuiltin;
  }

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

  function packageType(filename) {
    let directory = dirname(filename);
    for (;;) {
      const text = native.readFile(join(directory, "package.json"));
      if (text !== null) {
        try {
          const manifest = JSON.parse(text);
          return manifest && manifest.type === "module" ? "module" : "commonjs";
        } catch (ignored) {
          return "commonjs";
        }
      }
      const parent = dirname(directory);
      if (parent === directory) {
        return "commonjs";
      }
      directory = parent;
    }
  }

  function isEsmFile(filename) {
    const suffix4 = filename.slice(-4);
    if (suffix4 === ".mjs") {
      return true;
    }
    if (suffix4 === ".cjs") {
      return false;
    }
    if (filename.slice(-3) === ".ts") {
      const source = native.readFile(filename);
      return source !== null && /(^|\n)\s*(import|export)\b/.test(source);
    }
    if (filename.slice(-3) === ".js") {
      return packageType(filename) === "module";
    }
    return false;
  }

  Object.defineProperty(globalThis, "__jsrt_esm_is_module", {
    value: function (filename) {
      return isEsmFile(filename);
    },
    writable: false,
    configurable: true,
    enumerable: false,
  });
  Object.defineProperty(globalThis, "__jsrt_esm_resolve", {
    value: function (request, parentFilename, conditions) {
      try {
        const transformed = applyResolveTransforms(String(request),
                                                   String(parentFilename));
        if (isBuiltin(transformed)) {
          return transformed;
        }
        return resolveRequest(transformed, String(parentFilename),
                              conditions || ["import", "node", "default"]);
      } catch (error) {
        return null;
      }
    },
    writable: false,
    configurable: true,
    enumerable: false,
  });
  Object.defineProperty(globalThis, "__jsrt_esm_require", {
    value: function (filename) {
      return loadModule(filename, null);
    },
    writable: false,
    configurable: true,
    enumerable: false,
  });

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

  /* Builtin availability and loading are lazy: the C side evaluates a
   * module's bytecode the first time it is required (or a lazy global such as
   * setTimeout/process/Buffer is read). */
  function isBuiltin(request) {
    return native.isBuiltin(request) || builtinAlias(request) !== undefined;
  }

  function getBuiltin(request) {
    const alias = builtinAlias(request);
    if (alias !== undefined) {
      const base = getTransformedBuiltin(alias.module);
      return alias.property === undefined ? base : base[alias.property];
    }
    return getTransformedBuiltin(request);
  }

  function loadAsFile(path) {
    if (native.statKind(path) === 1) {
      return path;
    }
    const extensions = [".js", ".json", ".ts", ".mjs", ".cjs"];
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


  function resolveExportsTarget(value, patternMatch, conditions) {
    conditions = conditions || ["require", "node", "default"];
    if (typeof value === "string") {
      return patternMatch === null ? value : value.split("*").join(patternMatch);
    }
    if (Array.isArray(value)) {
      for (let i = 0; i < value.length; i++) {
        const resolved = resolveExportsTarget(value[i], patternMatch, conditions);
        if (resolved !== null) {
          return resolved;
        }
      }
      return null;
    }
    if (value !== null && typeof value === "object") {
      for (let i = 0; i < conditions.length; i++) {
        if (value[conditions[i]] !== undefined) {
          const resolved = resolveExportsTarget(
            value[conditions[i]], patternMatch, conditions);
          if (resolved !== null) {
            return resolved;
          }
        }
      }
    }
    return null;
  }

  function resolvePackageExports(packageDirectory, subpath, manifest, conditions) {
    const exportsField = manifest.exports;
    if (exportsField === undefined || exportsField === null) {
      return null;
    }
    const key = subpath === "" ? "." : "./" + subpath;
    if (typeof exportsField === "string" || Array.isArray(exportsField)) {
      return key === "." ? resolveExportsTarget(exportsField, null, conditions) : null;
    }
    if (typeof exportsField !== "object") {
      return null;
    }
    const keys = Object.keys(exportsField);
    let hasSubpaths = false;
    for (let i = 0; i < keys.length; i++) {
      if (keys[i].slice(0, 1) === ".") {
        hasSubpaths = true;
        break;
      }
    }
    if (!hasSubpaths) {
      return key === "." ? resolveExportsTarget(exportsField, null, conditions) : null;
    }
    if (exportsField[key] !== undefined) {
      return resolveExportsTarget(exportsField[key], null, conditions);
    }
    for (let i = 0; i < keys.length; i++) {
      const pattern = keys[i];
      const star = pattern.indexOf("*");
      if (star === -1) {
        continue;
      }
      const prefix = pattern.slice(0, star);
      const suffix = pattern.slice(star + 1);
      if (key.length >= prefix.length + suffix.length &&
          key.slice(0, prefix.length) === prefix &&
          key.slice(key.length - suffix.length) === suffix) {
        const match = key.slice(prefix.length, key.length - suffix.length);
        const resolved = resolveExportsTarget(
          exportsField[pattern], match, conditions);
        if (resolved !== null) {
          return resolved;
        }
      }
    }
    return null;
  }

  function resolveBareWithExports(request, parentFilename, conditions) {
    let packageName = request;
    let subpath = "";
    if (request.slice(0, 1) === "@") {
      const parts = request.split("/");
      if (parts.length >= 2) {
        packageName = parts[0] + "/" + parts[1];
        subpath = parts.slice(2).join("/");
      }
    } else {
      const slash = request.indexOf("/");
      if (slash !== -1) {
        packageName = request.slice(0, slash);
        subpath = request.slice(slash + 1);
      }
    }
    let directory = dirname(canonicalizePath(parentFilename));
    for (;;) {
      const packageDirectory = join(directory, "node_modules", packageName);
      const manifestPath = join(packageDirectory, "package.json");
      if (native.statKind(manifestPath) === 1) {
        const text = native.readFile(manifestPath);
        if (text !== null) {
          let manifest = null;
          try {
            manifest = JSON.parse(text);
          } catch (ignored) {
            manifest = null;
          }
          if (manifest !== null && manifest.exports !== undefined) {
            const target = resolvePackageExports(
              packageDirectory, subpath, manifest, conditions);
            if (target !== null) {
              const resolved = join(packageDirectory, target);
              return loadAsFile(resolved) || loadAsDirectory(resolved, 0);
            }
            throw makeError(
              "ERR_PACKAGE_PATH_NOT_EXPORTED",
              "Package subpath '" + (subpath === "" ? "." : "./" + subpath) +
                "' is not defined by \"exports\" in " + manifestPath
            );
          }
        }
      }
      const parent = dirname(directory);
      if (parent === directory) {
        break;
      }
      directory = parent;
    }
    return null;
  }


  function resolveImportsTarget(packageDirectory, specifier, manifest) {
    const importsField = manifest.imports;
    if (importsField === null || typeof importsField !== "object") {
      return null;
    }
    if (importsField[specifier] !== undefined) {
      return resolveExportsTarget(importsField[specifier], null);
    }
    const keys = Object.keys(importsField);
    for (let i = 0; i < keys.length; i++) {
      const pattern = keys[i];
      const star = pattern.indexOf("*");
      if (star === -1) {
        continue;
      }
      const prefix = pattern.slice(0, star);
      const suffix = pattern.slice(star + 1);
      if (specifier.length >= prefix.length + suffix.length &&
          specifier.slice(0, prefix.length) === prefix &&
          specifier.slice(specifier.length - suffix.length) === suffix) {
        const match = specifier.slice(prefix.length, specifier.length - suffix.length);
        const resolved = resolveExportsTarget(importsField[pattern], match);
        if (resolved !== null) {
          return resolved;
        }
      }
    }
    return null;
  }

  function resolveImportsRequest(request, parentFilename) {
    let directory = dirname(parentFilename);
    for (;;) {
      const manifestPath = join(directory, "package.json");
      if (native.statKind(manifestPath) === 1) {
        const text = native.readFile(manifestPath);
        if (text !== null) {
          let manifest = null;
          try {
            manifest = JSON.parse(text);
          } catch (ignored) {
            manifest = null;
          }
          if (manifest !== null && manifest.imports !== undefined) {
            const target = resolveImportsTarget(directory, request, manifest);
            if (target === null) {
              throw makeError(
                "ERR_PACKAGE_IMPORT_NOT_DEFINED",
                "Package import specifier '" + request +
                  "' is not defined in " + manifestPath
              );
            }
            if (target.slice(0, 2) === "./" || target.slice(0, 3) === "../") {
              const resolved = join(directory, target);
              const found = loadAsFile(resolved) || loadAsDirectory(resolved, 0);
              if (found === null) {
                throw notFound(request, parentFilename);
              }
              return found;
            }
            return resolveRequest(target, join(directory, "package.json"));
          }
        }
      }
      const parent = dirname(directory);
      if (parent === directory) {
        break;
      }
      directory = parent;
    }
    return null;
  }

  function canonicalizePath(path) {
    let text = String(path);
    if (text.slice(0, 7) === "file://") {
      text = decodeURIComponent(text.slice(7));
    }
    /* Android exposes the app data directory as both /data/user/<id>/<pkg>
     * and /data/data/<pkg>. Normalise to the /data/data spelling. */
    text = text.replace(/^\/data\/user\/[^/]+\//, "/data/data/");
    if (typeof native.realpath !== "function") {
      return text;
    }
    const resolved = native.realpath(text);
    if (resolved !== null && resolved !== undefined) {
      return String(resolved);
    }
    /* The target may not exist yet (module id under construction). Resolve
     * the deepest existing ancestor and append the remaining components. */
    const parts = text.split("/");
    const tail = [];
    while (parts.length > 1) {
      parts.pop();
      const prefix = parts.join("/") || "/";
      const real = native.realpath(prefix);
      if (real !== null && real !== undefined) {
        return join(String(real), tail.reverse().join("/"));
      }
      if (prefix === "/") {
        break;
      }
      tail.push(parts[parts.length - 1]);
    }
    return text;
  }

  function resolveRequest(request, parentFilename, conditions) {
    if (isBuiltin(request)) {
      return request;
    }
    if (typeof request === "string" && request.slice(0, 7) === "file://") {
      return canonicalizePath(request);
    }
    if (isAbsolute(request) || request === "." || request === ".." ||
        request.slice(0, 2) === "./" || request.slice(0, 3) === "../") {
      const base = isAbsolute(request)
        ? canonicalizePath(request)
        : join(dirname(canonicalizePath(parentFilename)), request);
      /* A trailing slash forces directory resolution: require('./dir/') must
       * not fall back to a sibling dir.js file. */
      const directoryOnly = request.slice(-1) === "/" ||
        (isAbsolute(request) ? false : request.slice(-1) === "/");
      const found = directoryOnly
        ? loadAsDirectory(base, 0)
        : loadAsFile(base) || loadAsDirectory(base, 0);
      if (found === null) {
        throw notFound(request, parentFilename);
      }
      return found;
    }
    if (request.slice(0, 1) === "#") {
      const imported = resolveImportsRequest(request, parentFilename);
      if (imported !== null) {
        return imported;
      }
      throw makeError(
        "ERR_PACKAGE_IMPORT_NOT_DEFINED",
        "Package import specifier '" + request + "' is not defined"
      );
    }
    const exported = resolveBareWithExports(request, parentFilename, conditions);
    if (exported !== null) {
      return exported;
    }
    let directory = dirname(canonicalizePath(parentFilename));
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
    const ModuleClass = globalThis.__jsrt_module_class;
    if (ModuleClass !== undefined && Array.isArray(ModuleClass.globalPaths)) {
      for (const base of ModuleClass.globalPaths) {
        const candidate = join(String(base), request);
        const found = loadAsFile(candidate) || loadAsDirectory(candidate, 0);
        if (found !== null) {
          return found;
        }
      }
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

  function resolveWithModuleHook(request, module) {
    const ModuleClass = globalThis.__jsrt_module_class;
    if (ModuleClass !== undefined && typeof ModuleClass._resolveFilename === "function" &&
        ModuleClass._resolveFilename.defaultResolve !== true) {
      try {
        const resolved = ModuleClass._resolveFilename(request, module);
        if (typeof resolved === "string") {
          return resolved;
        }
      } catch (ignored) {
        /* fall back to the built-in resolver */
      }
    }
    return resolveRequest(request, module.filename);
  }

  Object.defineProperty(global, "__jsrt_module_register_resolve_hook", {
    value: function (callback) {
      if (typeof callback === "function") {
        resolveTransformRegistry.push(callback);
      }
    },
    writable: false,
    enumerable: false,
    configurable: true,
  });
  Object.defineProperty(global, "__jsrt_module_register_builtin_hook", {
    value: function (name, callback) {
      registerBuiltinTransform(name, callback);
    },
    writable: false,
    enumerable: false,
    configurable: true,
  });

  Object.defineProperty(global, "__jsrt_is_builtin", {
    value: function (name) {
      return isBuiltin(String(name));
    },
    writable: false,
    enumerable: false,
    configurable: true,
  });
  Object.defineProperty(global, "__jsrt_loader_load", {
    value: function (request, parentFilename) {
      const transformed = applyResolveTransforms(String(request),
                                                 String(parentFilename));
      if (transformed !== null && typeof transformed === "object") {
        const filename = transformed.filename;
        if (cache[filename] !== undefined) {
          return cache[filename].exports;
        }
        const virtualModule = createModule(filename, null);
        virtualModule.source = transformed.source;
        cache[filename] = virtualModule;
        executeModule(virtualModule);
        return virtualModule.exports;
      }
      if (isBuiltin(transformed)) {
        return getBuiltin(transformed);
      }
      return loadModule(resolveWithModuleHook(transformed, {
        filename: String(parentFilename),
        parent: null,
        children: [],
      }), null);
    },
    writable: false,
    enumerable: false,
    configurable: true,
  });

  Object.defineProperty(global, "__jsrt_loader_resolve", {
    value: function (request, parentFilename) {
      return resolveRequest(String(request), String(parentFilename));
    },
    writable: false,
    enumerable: false,
    configurable: true,
  });

  function makeRequire(module) {
    function require(request) {
      if (typeof request !== "string") {
        throw makeError(
          "ERR_INVALID_ARG_TYPE",
          'The "id" argument must be of type string. Received ' + typeof request
        );
      }
      const ModuleClass = globalThis.__jsrt_module_class;
      if (ModuleClass !== undefined && typeof ModuleClass._load === "function" &&
          ModuleClass._load.defaultLoad !== true) {
        return ModuleClass._load(request, module, false);
      }
      const transformed = applyResolveTransforms(request, module.filename);
      if (transformed !== null && typeof transformed === "object") {
        const filename = transformed.filename;
        if (cache[filename] !== undefined) {
          return cache[filename].exports;
        }
        const virtualModule = createModule(filename, module);
        virtualModule.source = transformed.source;
        cache[filename] = virtualModule;
        executeModule(virtualModule);
        return virtualModule.exports;
      }
      if (isBuiltin(transformed)) {
        return getBuiltin(transformed);
      }
      return loadModule(resolveWithModuleHook(transformed, module), module);
    }
    require.resolve = function resolve(request) {
      if (typeof request !== "string") {
        throw makeError(
          "ERR_INVALID_ARG_TYPE",
          'The "request" argument must be of type string. Received ' +
            typeof request
        );
      }
      const ModuleClass = globalThis.__jsrt_module_class;
      if (ModuleClass !== undefined && typeof ModuleClass._load === "function" &&
          ModuleClass._load.defaultLoad !== true) {
        return ModuleClass._load(request, module, false);
      }
      const transformed = applyResolveTransforms(request, module.filename);
      if (transformed !== null && typeof transformed === "object") {
        return transformed.filename;
      }
      if (isBuiltin(transformed)) {
        return transformed;
      }
      return resolveWithModuleHook(transformed, module);
    };
    require.cache = cache;
    require.main = mainModule;
    require.extensions = requireExtensions;
    require.resolve.paths = function paths(request) {
      if (isBuiltin(request)) {
        return null;
      }
      const ModuleClass = globalThis.__jsrt_module_class;
      if (ModuleClass !== undefined &&
          typeof ModuleClass._nodeModulePaths === "function") {
        return ModuleClass._nodeModulePaths(dirname(module.filename));
      }
      return [join(dirname(module.filename), "node_modules")];
    };
    return require;
  }

  function preloadDynamicImports(source, filename) {
    if (source === null || source === undefined || source.indexOf("import(") === -1) {
      return;
    }
    const pattern = /\bimport\s*\(\s*['"]([^'"]+)['"]\s*\)/g;
    let match;
    while ((match = pattern.exec(source)) !== null) {
      const specifier = match[1];
      try {
        if (isBuiltin(specifier)) {
          getBuiltin(specifier);
          continue;
        }
        const resolved = globalThis.__jsrt_esm_resolve(specifier, filename);
        if (resolved !== null && resolved !== undefined) {
          if (globalThis.__jsrt_esm_is_module(resolved)) {
            native.loadEsm(resolved);
          } else {
            globalThis.__jsrt_esm_require(resolved);
          }
        }
      } catch (ignored) {
        /* The import() call itself will report the error. */
      }
    }
  }

  function executeModule(module) {
    const filename = module.filename;
    const extensionIndex = filename.lastIndexOf(".");
    if (extensionIndex !== -1) {
      const extension = filename.slice(extensionIndex);
      const handler = requireExtensions[extension];
      if (typeof handler === "function" && handler.defaultHandler !== true) {
        handler(module, filename);
        module.loaded = true;
        if (module.parent !== null) {
          module.parent.children.push(module);
        }
        return;
      }
    }
    if (filename.slice(-5) === ".json") {
      module.exports = readJsonModule(
        filename,
        module.parent !== null ? module.parent.filename : null
      );
      module.loaded = true;
      return;
    }
    if (isEsmFile(filename)) {
      module.exports = native.loadEsm(filename);
      module.loaded = true;
      return;
    }
    if (filename.slice(-5) === ".node") {
      const nativeRequire = makeRequire(module);
      module.exports = nativeRequire("node:napi").load(filename);
      module.loaded = true;
      return;
    }
    if (filename.slice(-5) === ".wasm") {
      const bytes = native.readFileBuffer(filename);
      if (bytes === null) {
        throw notFound(filename, module.parent !== null ? module.parent.filename : null);
      }
      const { WebAssembly } = makeRequire(module)("node:wasm");
      const wasmModule = new WebAssembly.Module(new Uint8Array(bytes));
      const wasmInstance = new WebAssembly.Instance(wasmModule, {});
      module.exports = wasmInstance.exports;
      module.loaded = true;
      return;
    }
    let source = module.source !== undefined ? module.source
      : native.readFile(filename);
    preloadDynamicImports(source, filename);
    if (source !== null && filename.slice(-3) === ".ts") {
      const stripped = makeRequire(module)("node:module_transform").stripTypes(
        source,
        filename
      );
      if (/\b(import|export)\b/.test(stripped)) {
        module.exports = native.loadEsm(filename);
        module.loaded = true;
        return;
      }
      source = stripped;
    }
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
    /* Android exposes app data under two aliases; share the module cache. */
    const canonical = canonicalizePath(filename);
    for (const key of Object.keys(cache)) {
      if (key !== filename && canonicalizePath(key) === canonical) {
        return cache[key].exports;
      }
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

  Object.defineProperty(global, "__jsrt_module_main_exports", {
    configurable: true,
    enumerable: false,
    get: function () {
      return mainModule !== null ? mainModule.exports : undefined;
    },
  });
  Object.defineProperty(global, "__jsrt_module_main_filename", {
    configurable: true,
    enumerable: false,
    get: function () {
      if (mainModule !== null && mainModule.filename !== undefined) {
        return mainModule.filename;
      }
      const proc = globalThis.process;
      return proc !== undefined && proc !== null && typeof proc.cwd === "function"
        ? proc.cwd() + "/index.js"
        : "/index.js";
    },
  });
  Object.defineProperty(global, "__jsrt_module_load_main", {
    value: loadMain,
    writable: false,
    enumerable: false,
    configurable: true,
  });
  Object.defineProperty(global, "__jsrt_module_begin_transform", {
    value: beginTransformPhase,
    writable: false,
    enumerable: false,
    configurable: true,
  });
  Object.defineProperty(global, "__jsrt_module_end_transform", {
    value: endTransformPhase,
    writable: false,
    enumerable: false,
    configurable: true,
  });
  /* Node.js exposes process/Buffer/timers as globals without evaluating their
   * modules at startup. Define lazy getters that load the module on first
   * access and then replace themselves with the real value. */
  function defineLazyGlobal(name, moduleName, select) {
    if (name in global) {
      return;
    }
    Object.defineProperty(global, name, {
      configurable: true,
      enumerable: false,
      get() {
        const exports = getBuiltin(moduleName);
        const value = select(exports);
        Object.defineProperty(global, name, {
          value: value,
          writable: true,
          configurable: true,
          enumerable: false,
        });
        return value;
      },
    });
  }

  defineLazyGlobal("process", "node:process", function (exports) {
    return exports;
  });
  defineLazyGlobal("Buffer", "node:buffer", function (exports) {
    return exports.Buffer;
  });
  defineLazyGlobal("console", "node:console", function (exports) {
    return exports;
  });
  defineLazyGlobal("crypto", "node:webcrypto", function (exports) {
    return exports.webcrypto;
  });
  defineLazyGlobal("performance", "node:perf_hooks", function (exports) {
    return exports.performance;
  });
  defineLazyGlobal("URL", "node:url", function (exports) {
    return exports.URL;
  });
  defineLazyGlobal("URLSearchParams", "node:url", function (exports) {
    return exports.URLSearchParams;
  });
  const globalModuleNames = [
    "Event",
    "EventTarget",
    "AbortController",
    "AbortSignal",
    "Blob",
    "File",
    "atob",
    "btoa",
    "structuredClone",
    "Headers",
    "Request",
    "Response",
    "FormData",
    "fetch",
    "WebSocket",
    "MessageEvent",
    "CloseEvent",
    "MessageChannel",
    "MessagePort",
    "BroadcastChannel",
    "Crypto",
    "CryptoKey",
    "SubtleCrypto",
    "URLPattern",
    "EventSource",
    "navigator",
  ];
  for (let i = 0; i < globalModuleNames.length; i++) {
    (function (name) {
      defineLazyGlobal(name, "node:global", function (exports) {
        return exports[name];
      });
    })(globalModuleNames[i]);
  }
  defineLazyGlobal("global", "node:global", function () {
    return globalThis;
  });
  defineLazyGlobal("Intl", "node:intl", function (exports) {
    return exports.Intl;
  });
  defineLazyGlobal("TextDecoder", "node:intl", function (exports) {
    return exports.TextDecoder;
  });
  defineLazyGlobal("TextEncoder", "node:intl", function (exports) {
    return exports.TextEncoder;
  });
  defineLazyGlobal("CompressionStream", "node:stream/web", function (exports) {
    return exports.CompressionStream;
  });
  defineLazyGlobal("DecompressionStream", "node:stream/web", function (exports) {
    return exports.DecompressionStream;
  });
  defineLazyGlobal("Temporal", "node:temporal", function (exports) {
    return exports.Temporal;
  });
  defineLazyGlobal("WebAssembly", "node:wasm", function (exports) {
    return exports.WebAssembly;
  });
  const timerGlobals = [
    "setTimeout",
    "clearTimeout",
    "setInterval",
    "clearInterval",
    "setImmediate",
    "clearImmediate",
  ];
  for (let i = 0; i < timerGlobals.length; i++) {
    (function (name) {
      defineLazyGlobal(name, "node:timers", function (exports) {
        return exports[name];
      });
    })(timerGlobals[i]);
  }

  /* Web Streams globals (Node.js exposes them globally). */
  const webStreamGlobals = [
    "ReadableStream",
    "ReadableStreamDefaultController",
    "ReadableStreamDefaultReader",
    "WritableStream",
    "WritableStreamDefaultWriter",
    "TransformStream",
    "TextEncoderStream",
    "TextDecoderStream",
    "CountQueuingStrategy",
    "ByteLengthQueuingStrategy",
  ];
  for (let i = 0; i < webStreamGlobals.length; i++) {
    (function (name) {
      defineLazyGlobal(name, "node:stream/web", function (exports) {
        return exports[name];
      });
    })(webStreamGlobals[i]);
  }

  Object.defineProperty(global, "__jsrt_module_transform_specifier", {
    value: function (specifier, parentFilename) {
      return applyResolveTransforms(String(specifier), String(parentFilename));
    },
    writable: false,
    enumerable: false,
    configurable: true,
  });
  Object.defineProperty(global, "__jsrt_module_import_value", {
    value: function (specifier, exportName) {
      const text = String(specifier);
      const base = { filename: process.cwd() + "/index.js", parent: null,
                     children: [] };
      const transformed = applyResolveTransforms(text, base.filename);
      let exports;
      if (transformed !== null && typeof transformed === "object") {
        const filename = transformed.filename;
        if (cache[filename] !== undefined) {
          exports = cache[filename].exports;
        } else {
          const virtualModule = createModule(filename, null);
          virtualModule.source = transformed.source;
          cache[filename] = virtualModule;
          executeModule(virtualModule);
          exports = virtualModule.exports;
        }
      } else if (isBuiltin(transformed)) {
        exports = getBuiltin(transformed);
      } else {
        exports = loadModule(resolveWithModuleHook(transformed, base), null);
      }
      if (exportName === undefined || exportName === null) {
        return exports;
      }
      const key = String(exportName);
      const value = exports !== null && exports !== undefined
        ? exports[key] : undefined;
      if (value === undefined) {
        const missing = new TypeError(
          "The requested module '" + text + "' does not provide an export named '" +
            key + "'");
        missing.code = "ERR_MODULE_NOT_FOUND";
        throw missing;
      }
      return value;
    },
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
})(globalThis.__jsrt_native);
