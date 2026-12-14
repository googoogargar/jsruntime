// node:path — POSIX path implementation (Node.js-compatible).
//
// The Android runtime only supports POSIX paths; the Windows implementation is
// intentionally absent (documented platform difference).
"use strict";

const sep = "/";
const delimiter = ":";

const CHAR_FORWARD_SLASH = 47;

function isPathSeparator(code) {
  return code === CHAR_FORWARD_SLASH;
}

function cwd() {
  const native = globalThis.__jsrt_native;
  return native && typeof native.cwd === "function" ? native.cwd() : "/";
}

function assertPath(path) {
  if (typeof path !== "string") {
    const error = new TypeError(
      'The "path" argument must be of type string. Received ' +
        (path === null ? "null" : "type " + typeof path)
    );
    error.code = "ERR_INVALID_ARG_TYPE";
    throw error;
  }
}

function normalizeString(path, allowAboveRoot) {
  let res = "";
  let lastSegmentLength = 0;
  let lastSlash = -1;
  let dots = 0;
  let code = 0;
  for (let i = 0; i <= path.length; ++i) {
    if (i < path.length) {
      code = path.charCodeAt(i);
    } else if (isPathSeparator(code)) {
      break;
    } else {
      code = CHAR_FORWARD_SLASH;
    }

    if (isPathSeparator(code)) {
      if (lastSlash === i - 1 || dots === 1) {
        // NOOP
      } else if (dots === 2) {
        if (
          res.length < 2 ||
          lastSegmentLength !== 2 ||
          res.charCodeAt(res.length - 1) !== 46 ||
          res.charCodeAt(res.length - 2) !== 46
        ) {
          if (res.length > 2) {
            const lastSlashIndex = res.lastIndexOf("/");
            if (lastSlashIndex === -1) {
              res = "";
              lastSegmentLength = 0;
            } else {
              res = res.slice(0, lastSlashIndex);
              lastSegmentLength = res.length - 1 - res.lastIndexOf("/");
            }
            lastSlash = i;
            dots = 0;
            continue;
          } else if (res.length !== 0) {
            res = "";
            lastSegmentLength = 0;
            lastSlash = i;
            dots = 0;
            continue;
          }
        }
        if (allowAboveRoot) {
          res += res.length > 0 ? "/.." : "..";
          lastSegmentLength = 2;
        }
      } else {
        if (res.length > 0) {
          res += "/" + path.slice(lastSlash + 1, i);
        } else {
          res = path.slice(lastSlash + 1, i);
        }
        lastSegmentLength = i - lastSlash - 1;
      }
      lastSlash = i;
      dots = 0;
    } else if (code === 46 && dots !== -1) {
      ++dots;
    } else {
      dots = -1;
    }
  }
  return res;
}

function normalize(path) {
  assertPath(path);
  if (path.length === 0) {
    return ".";
  }
  const isAbsolute = path.charCodeAt(0) === CHAR_FORWARD_SLASH;
  const trailingSeparator =
    path.charCodeAt(path.length - 1) === CHAR_FORWARD_SLASH;
  let result = normalizeString(path, !isAbsolute);
  if (result.length === 0) {
    if (isAbsolute) {
      return "/";
    }
    return trailingSeparator ? "./" : ".";
  }
  if (trailingSeparator) {
    result += "/";
  }
  return isAbsolute ? "/" + result : result;
}

function isAbsolute(path) {
  assertPath(path);
  return path.length > 0 && path.charCodeAt(0) === CHAR_FORWARD_SLASH;
}

function join() {
  if (arguments.length === 0) {
    return ".";
  }
  let joined;
  for (let i = 0; i < arguments.length; ++i) {
    const arg = arguments[i];
    assertPath(arg);
    if (arg.length > 0) {
      joined = joined === undefined ? arg : joined + "/" + arg;
    }
  }
  if (joined === undefined) {
    return ".";
  }
  return normalize(joined);
}

function resolve() {
  let resolvedPath = "";
  let resolvedAbsolute = false;
  for (let i = arguments.length - 1; i >= 0 && !resolvedAbsolute; i--) {
    const path = arguments[i];
    assertPath(path);
    if (path.length === 0) {
      continue;
    }
    resolvedPath = path + "/" + resolvedPath;
    resolvedAbsolute = path.charCodeAt(0) === CHAR_FORWARD_SLASH;
  }
  if (!resolvedAbsolute) {
    resolvedPath = cwd() + "/" + resolvedPath;
    resolvedAbsolute = true;
  }
  resolvedPath = normalizeString(resolvedPath, !resolvedAbsolute);
  if (resolvedAbsolute) {
    return "/" + resolvedPath;
  }
  return resolvedPath.length > 0 ? resolvedPath : ".";
}

function relative(from, to) {
  assertPath(from);
  assertPath(to);
  if (from === to) {
    return "";
  }
  const fromResolved = resolve(from);
  const toResolved = resolve(to);
  if (fromResolved === toResolved) {
    return "";
  }
  const fromStart = 1;
  const fromEnd = fromResolved.length;
  const fromLen = fromEnd - fromStart;
  const toStart = 1;
  const toLen = toResolved.length - toStart;

  const length = fromLen < toLen ? fromLen : toLen;
  let lastCommonSep = -1;
  let i = 0;
  for (; i < length; i++) {
    const fromCode = fromResolved.charCodeAt(fromStart + i);
    if (fromCode !== toResolved.charCodeAt(toStart + i)) {
      break;
    } else if (fromCode === CHAR_FORWARD_SLASH) {
      lastCommonSep = i;
    }
  }
  if (i === length) {
    if (toLen > length) {
      if (toResolved.charCodeAt(toStart + i) === CHAR_FORWARD_SLASH) {
        return toResolved.slice(toStart + i + 1);
      }
      if (i === 0) {
        return toResolved.slice(toStart + i);
      }
    }
    if (fromLen > length) {
      if (fromResolved.charCodeAt(fromStart + i) === CHAR_FORWARD_SLASH) {
        lastCommonSep = i;
      }
    }
  }
  let out = "";
  for (i = fromStart + lastCommonSep + 1; i <= fromEnd; ++i) {
    if (i === fromEnd || fromResolved.charCodeAt(i) === CHAR_FORWARD_SLASH) {
      out += out.length === 0 ? ".." : "/..";
    }
  }
  return out + toResolved.slice(toStart + lastCommonSep);
}

function dirname(path) {
  assertPath(path);
  if (path.length === 0) {
    return ".";
  }
  const hasRoot = path.charCodeAt(0) === CHAR_FORWARD_SLASH;
  let end = -1;
  let matchedSlash = true;
  for (let i = path.length - 1; i >= 1; --i) {
    if (path.charCodeAt(i) === CHAR_FORWARD_SLASH) {
      if (!matchedSlash) {
        end = i;
        break;
      }
    } else {
      matchedSlash = false;
    }
  }
  if (end === -1) {
    return hasRoot ? "/" : ".";
  }
  if (hasRoot && end === 1) {
    return "//";
  }
  return path.slice(0, end);
}

function basename(path, suffix) {
  if (suffix !== undefined) {
    assertPath(suffix);
  }
  assertPath(path);
  let start = 0;
  let end = -1;
  let matchedSlash = true;
  if (suffix !== undefined && suffix.length > 0 && suffix.length <= path.length) {
    if (suffix === path) {
      return "";
    }
    let extIdx = suffix.length - 1;
    let firstNonSlashEnd = -1;
    for (let i = path.length - 1; i >= 0; --i) {
      const code = path.charCodeAt(i);
      if (code === CHAR_FORWARD_SLASH) {
        if (!matchedSlash) {
          start = i + 1;
          break;
        }
      } else {
        if (firstNonSlashEnd === -1) {
          matchedSlash = false;
          firstNonSlashEnd = i + 1;
        }
        if (extIdx >= 0) {
          if (code === suffix.charCodeAt(extIdx)) {
            if (--extIdx === -1) {
              end = i;
            }
          } else {
            extIdx = -1;
            end = firstNonSlashEnd;
          }
        }
      }
    }
    if (start === end) {
      end = firstNonSlashEnd;
    } else if (end === -1) {
      end = path.length;
    }
    return path.slice(start, end);
  }
  for (let i = path.length - 1; i >= 0; --i) {
    if (path.charCodeAt(i) === CHAR_FORWARD_SLASH) {
      if (!matchedSlash) {
        start = i + 1;
        break;
      }
    } else if (end === -1) {
      matchedSlash = false;
      end = i + 1;
    }
  }
  if (end === -1) {
    return "";
  }
  return path.slice(start, end);
}

function extname(path) {
  assertPath(path);
  let startDot = -1;
  let startPart = 0;
  let end = -1;
  let matchedSlash = true;
  let preDotState = 0;
  for (let i = path.length - 1; i >= 0; --i) {
    const code = path.charCodeAt(i);
    if (code === CHAR_FORWARD_SLASH) {
      if (!matchedSlash) {
        startPart = i + 1;
        break;
      }
      continue;
    }
    if (end === -1) {
      matchedSlash = false;
      end = i + 1;
    }
    if (code === 46) {
      if (startDot === -1) {
        startDot = i;
      } else if (preDotState !== 1) {
        preDotState = 1;
      }
    } else if (startDot !== -1) {
      preDotState = -1;
    }
  }
  if (
    startDot === -1 ||
    end === -1 ||
    preDotState === 0 ||
    (preDotState === 1 &&
      startDot === end - 1 &&
      startDot === startPart + 1)
  ) {
    return "";
  }
  return path.slice(startDot, end);
}

function format(pathObject) {
  if (pathObject === null || typeof pathObject !== "object") {
    const error = new TypeError(
      'The "pathObject" argument must be of type object. Received ' +
        (pathObject === null ? "null" : "type " + typeof pathObject)
    );
    error.code = "ERR_INVALID_ARG_TYPE";
    throw error;
  }
  const dir = pathObject.dir || pathObject.root;
  const base =
    pathObject.base || (pathObject.name || "") + (pathObject.ext || "");
  if (!dir) {
    return base;
  }
  if (dir === pathObject.root) {
    return dir + base;
  }
  return dir + "/" + base;
}

function parse(path) {
  assertPath(path);
  const ret = { root: "", dir: "", base: "", ext: "", name: "" };
  if (path.length === 0) {
    return ret;
  }
  const isAbsolutePath = path.charCodeAt(0) === CHAR_FORWARD_SLASH;
  let start;
  if (isAbsolutePath) {
    ret.root = "/";
    start = 1;
  } else {
    start = 0;
  }
  let startDot = -1;
  let startPart = 0;
  let end = -1;
  let matchedSlash = true;
  let i = path.length - 1;
  let preDotState = 0;
  for (; i >= start; --i) {
    const code = path.charCodeAt(i);
    if (code === CHAR_FORWARD_SLASH) {
      if (!matchedSlash) {
        startPart = i + 1;
        break;
      }
      continue;
    }
    if (end === -1) {
      matchedSlash = false;
      end = i + 1;
    }
    if (code === 46) {
      if (startDot === -1) {
        startDot = i;
      } else if (preDotState !== 1) {
        preDotState = 1;
      }
    } else if (startDot !== -1) {
      preDotState = -1;
    }
  }
  if (end !== -1) {
    const startOfBase = startPart === 0 && isAbsolutePath ? 1 : startPart;
    if (startDot === -1 || preDotState === 0 ||
        (preDotState === 1 && startDot === end - 1 && startDot === startPart + 1)) {
      ret.base = path.slice(startOfBase, end);
      ret.name = ret.base;
    } else {
      ret.name = path.slice(startOfBase, startDot);
      ret.base = path.slice(startOfBase, end);
      ret.ext = path.slice(startDot, end);
    }
  }
  if (startPart > 0) {
    ret.dir = path.slice(0, startPart - 1);
  } else if (isAbsolutePath) {
    ret.dir = "/";
  }
  return ret;
}

function matchesGlob(pathValue, pattern) {
  const minimatch = require("node:minimatch").minimatch;
  const subject = String(pathValue).split(pathModule.sep === "\\" ? "\\" : "/").join("/");
  const target = String(pattern).split(pathModule.sep === "\\" ? "\\" : "/").join("/");
  return minimatch(subject, target);
}

function toNamespacedPath(path) {
  return path;
}

const pathModule = {
  sep: sep,
  delimiter: delimiter,
  normalize: normalize,
  isAbsolute: isAbsolute,
  join: join,
  resolve: resolve,
  relative: relative,
  dirname: dirname,
  basename: basename,
  extname: extname,
  format: format,
  parse: parse,
  toNamespacedPath: toNamespacedPath,
  matchesGlob: matchesGlob,
};

/* A minimal win32 surface for cross-platform path code running on POSIX hosts.
 * Only separator/absolute handling is emulated; the POSIX implementation above
 * remains the native behaviour on Android. */
const win32Sep = "\\";
const win32Delimiter = ";";

function win32Normalize(path) {
  assertPath(path);
  if (path.length === 0) {
    return ".";
  }
  const unc = path.slice(0, 2) === "\\\\";
  let text = unc ? path.slice(2) : path;
  const drive = /^[A-Za-z]:/.exec(text);
  let prefix = "";
  if (drive !== null) {
    prefix = drive[0].toUpperCase();
    text = text.slice(2);
  } else if (unc) {
    const parts = text.split(/[\\/]/).filter(Boolean);
    if (parts.length >= 2) {
      prefix = "\\\\" + parts.shift() + "\\" + parts.shift();
      text = parts.join("\\");
    }
  }
  const absolute = text.length > 0 && (text[0] === "\\" || text[0] === "/");
  const parts = [];
  for (const part of text.split(/[\\/]/)) {
    if (part === "" || part === ".") {
      continue;
    }
    if (part === "..") {
      if (parts.length > 0 && parts[parts.length - 1] !== "..") {
        parts.pop();
      } else if (!absolute && prefix === "") {
        parts.push("..");
      }
      continue;
    }
    parts.push(part);
  }
  let result = prefix;
  if ((absolute || prefix.indexOf("\\\\") === 0) && result !== "" &&
      result[result.length - 1] !== "\\") {
    result += "\\";
  } else if (absolute && prefix === "") {
    result = "\\";
  }
  result += parts.join("\\");
  return result === "" ? "." : result;
}

function win32IsAbsolute(path) {
  assertPath(path);
  return path.length > 0 &&
    (path[0] === "\\" || path[0] === "/" ||
     (path.length >= 3 && path[1] === ":" &&
      (path[2] === "\\" || path[2] === "/")));
}

function win32Join() {
  const parts = [];
  for (let i = 0; i < arguments.length; i++) {
    if (arguments[i] !== "" && arguments[i] !== undefined && arguments[i] !== null) {
      parts.push(String(arguments[i]));
    }
  }
  return parts.length === 0 ? "." : win32Normalize(parts.join("\\"));
}

function win32Dirname(path) {
  assertPath(path);
  const normalized = win32Normalize(path);
  const drive = /^[A-Za-z]:\\?/.exec(normalized);
  const offset = drive !== null ? drive[0].length : 0;
  const index = normalized.lastIndexOf("\\", normalized.length - 2);
  if (index < offset) {
    return drive !== null ? normalized.slice(0, offset) : ".";
  }
  return normalized.slice(0, index) || "\\";
}

function win32Basename(path, ext) {
  assertPath(path);
  const normalized = win32Normalize(path);
  const index = normalized.lastIndexOf("\\");
  let base = index === -1 ? normalized : normalized.slice(index + 1);
  if (ext !== undefined) {
    const suffix = String(ext);
    if (suffix.length > 0 && base.length > suffix.length &&
        base.slice(-suffix.length) === suffix) {
      base = base.slice(0, -suffix.length);
    }
  }
  return base;
}

function win32Extname(path) {
  const base = win32Basename(path);
  const index = base.lastIndexOf(".");
  return index <= 0 || index === base.length - 1 ? "" : base.slice(index);
}

function win32ToNamespacedPath(path) {
  assertPath(path);
  return path;
}

function win32Resolve() {
  const parts = [];
  for (let i = arguments.length - 1; i >= 0; i--) {
    const part = String(arguments[i]);
    if (part.length === 0) {
      continue;
    }
    parts.unshift(part);
    if (win32IsAbsolute(part)) {
      break;
    }
  }
  if (parts.length === 0) {
    return cwd().replace(/\//g, "\\");
  }
  const first = parts[0];
  const drive = /^[A-Za-z]:/.exec(first);
  let base = drive !== null ? first.slice(0, 3) : "";
  let rest = drive !== null ? first.slice(3) : first;
  if (rest === "" || rest === "\\" || rest === "/") {
    base += "\\";
    rest = "";
  }
  const segments = [];
  for (let i = 1; i < parts.length; i++) {
    segments.push(parts[i]);
  }
  const combined = win32Normalize(
    base + (base.endsWith("\\") ? "" : "\\") + rest +
      (segments.length > 0 ? "\\" + segments.join("\\") : "")
  );
  return combined;
}

function win32Relative(from, to) {
  assertPath(from);
  assertPath(to);
  const fromResolved = win32Resolve(from);
  const toResolved = win32Resolve(to);
  if (fromResolved.toLowerCase() === toResolved.toLowerCase()) {
    return "";
  }
  const fromParts = fromResolved.split("\\").filter(Boolean);
  const toParts = toResolved.split("\\").filter(Boolean);
  while (fromParts.length > 0 && toParts.length > 0 &&
         fromParts[0].toLowerCase() === toParts[0].toLowerCase()) {
    fromParts.shift();
    toParts.shift();
  }
  const result = [];
  for (let i = 0; i < fromParts.length; i++) {
    result.push("..");
  }
  return result.concat(toParts).join("\\");
}

const win32 = {
  sep: win32Sep,
  delimiter: win32Delimiter,
  normalize: win32Normalize,
  isAbsolute: win32IsAbsolute,
  join: win32Join,
  dirname: win32Dirname,
  basename: win32Basename,
  extname: win32Extname,
  toNamespacedPath: win32ToNamespacedPath,
  resolve: win32Resolve,
  relative: win32Relative,
  format: format,
  parse: parse,
  matchesGlob: matchesGlob,
};

/* Node.js: require('path').posix === require('path'). */
pathModule.posix = pathModule;
pathModule.win32 = win32;

module.exports = pathModule;
