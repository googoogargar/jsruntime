// node:url — WHATWG URL, URLSearchParams and related helpers.
//
// Parsing and component updates are performed by ada (through __jsrt_url) so
// the URL parser follows the WHATWG specification exactly.
"use strict";

const native = globalThis.__jsrt_url;
const objectUrls = new Map();
let objectUrlCounter = 0;
const punycode = require("node:punycode");
const { Buffer } = require("node:buffer");

const FIELDS = {
  href: 1,
  protocol: 2,
  username: 3,
  password: 4,
  host: 5,
  hostname: 6,
  port: 7,
  pathname: 8,
  search: 9,
  hash: 10,
  origin: 11,
};

function encodeQueryComponent(value) {
  return encodeURIComponent(String(value))
    .replace(/[!'()~]/g, function (character) {
      return "%" + character.charCodeAt(0).toString(16).toUpperCase();
    })
    .replace(/%20/g, "+");
}

function decodeQueryComponent(value) {
  const text = String(value).replace(/\+/g, " ");
  try {
    return decodeURIComponent(text);
  } catch (ignored) {
    /* WHATWG "percent-decode then UTF-8 decode": invalid sequences become
     * U+FFFD while valid escapes are still decoded. */
    let out = "";
    let bytes = [];
    function flush() {
      if (bytes.length !== 0) {
        out += Buffer.from(bytes).toString("utf8");
        bytes = [];
      }
    }
    for (let i = 0; i < text.length; i++) {
      if (
        text[i] === "%" &&
        i + 2 < text.length &&
        /^[0-9a-fA-F]{2}$/.test(text.slice(i + 1, i + 3))
      ) {
        bytes.push(parseInt(text.slice(i + 1, i + 3), 16));
        i += 2;
      } else {
        flush();
        out += text[i];
      }
    }
    flush();
    return out;
  }
}

class URLSearchParams {
  constructor(init, onChange) {
    this._list = [];
    this._onChange = typeof onChange === "function" ? onChange : null;
    if (init === undefined || init === null) {
      return;
    }
    if (typeof init === "string") {
      this._parse(init);
      return;
    }
    if (init instanceof URLSearchParams) {
      for (let i = 0; i < init._list.length; i++) {
        this._list.push([init._list[i][0], init._list[i][1]]);
      }
      return;
    }
    if (typeof init[Symbol.iterator] === "function") {
      for (const pair of init) {
        if (pair === null || typeof pair !== "object") {
          throw new TypeError("Each query pair must be an iterable [name, value] tuple");
        }
        this.append(pair[0], pair[1]);
      }
      return;
    }
    if (typeof init === "object") {
      const keys = Object.keys(init);
      for (let i = 0; i < keys.length; i++) {
        this.append(keys[i], init[keys[i]]);
      }
      return;
    }
    throw new TypeError("Cannot initialize URLSearchParams from this value");
  }

  _parse(input) {
    let text = String(input);
    if (text.length > 0 && text[0] === "?") {
      text = text.slice(1);
    }
    if (text.length === 0) {
      return;
    }
    const parts = text.split("&");
    for (let i = 0; i < parts.length; i++) {
      const part = parts[i];
      if (part.length === 0) {
        continue;
      }
      const equals = part.indexOf("=");
      const name = equals === -1 ? part : part.slice(0, equals);
      const value = equals === -1 ? "" : part.slice(equals + 1);
      this._list.push([decodeQueryComponent(name), decodeQueryComponent(value)]);
    }
  }

  _resetFromString(input) {
    this._list = [];
    this._parse(input);
  }

  _changed() {
    if (this._onChange !== null) {
      this._onChange();
    }
  }

  append(name, value) {
    this._list.push([String(name), String(value)]);
    this._changed();
  }

  delete(name, value) {
    const target = String(name);
    const hasValue = arguments.length > 1;
    const valueText = hasValue ? String(value) : undefined;
    const kept = [];
    for (let i = 0; i < this._list.length; i++) {
      const entry = this._list[i];
      if (entry[0] === target && (!hasValue || entry[1] === valueText)) {
        continue;
      }
      kept.push(entry);
    }
    this._list = kept;
    this._changed();
  }

  get(name) {
    const target = String(name);
    for (let i = 0; i < this._list.length; i++) {
      if (this._list[i][0] === target) {
        return this._list[i][1];
      }
    }
    return null;
  }

  getAll(name) {
    const target = String(name);
    const values = [];
    for (let i = 0; i < this._list.length; i++) {
      if (this._list[i][0] === target) {
        values.push(this._list[i][1]);
      }
    }
    return values;
  }

  has(name, value) {
    const target = String(name);
    const hasValue = arguments.length > 1;
    const valueText = hasValue ? String(value) : undefined;
    for (let i = 0; i < this._list.length; i++) {
      if (this._list[i][0] === target && (!hasValue || this._list[i][1] === valueText)) {
        return true;
      }
    }
    return false;
  }

  set(name, value) {
    const target = String(name);
    const valueText = String(value);
    let found = false;
    const kept = [];
    for (let i = 0; i < this._list.length; i++) {
      const entry = this._list[i];
      if (entry[0] !== target) {
        kept.push(entry);
      } else if (!found) {
        kept.push([target, valueText]);
        found = true;
      }
    }
    if (!found) {
      kept.push([target, valueText]);
    }
    this._list = kept;
    this._changed();
  }

  sort() {
    /* Stable sort by code units of the names. */
    const indexed = this._list.map(function (entry, index) {
      return { entry: entry, index: index };
    });
    indexed.sort(function (a, b) {
      const nameA = a.entry[0];
      const nameB = b.entry[0];
      if (nameA < nameB) return -1;
      if (nameA > nameB) return 1;
      return a.index - b.index;
    });
    this._list = indexed.map(function (item) {
      return item.entry;
    });
    this._changed();
  }

  forEach(callback, thisArg) {
    if (typeof callback !== "function") {
      throw new TypeError("The callback argument must be a function");
    }
    const snapshot = this._list.slice();
    for (let i = 0; i < snapshot.length; i++) {
      callback.call(thisArg, snapshot[i][1], snapshot[i][0], this);
    }
  }

  *keys() {
    for (let i = 0; i < this._list.length; i++) {
      yield this._list[i][0];
    }
  }

  *values() {
    for (let i = 0; i < this._list.length; i++) {
      yield this._list[i][1];
    }
  }

  *entries() {
    for (let i = 0; i < this._list.length; i++) {
      yield [this._list[i][0], this._list[i][1]];
    }
  }

  [Symbol.iterator]() {
    return this.entries();
  }

  get size() {
    return this._list.length;
  }

  toString() {
    const parts = [];
    for (let i = 0; i < this._list.length; i++) {
      parts.push(
        encodeQueryComponent(this._list[i][0]) +
          "=" +
          encodeQueryComponent(this._list[i][1])
      );
    }
    return parts.join("&");
  }
}

class URL {
  constructor(input, base) {
    const baseArgument = base === undefined ? undefined : String(base);
    const handle = native.parse(String(input), baseArgument);
    if (handle === null) {
      const error = new TypeError("Invalid URL");
      error.code = "ERR_INVALID_URL";
      error.input = String(input);
      throw error;
    }
    this._handle = handle;
    this._searchParams = null;
  }

  static canParse(input, base) {
    return native.canParse(
      String(input),
      base === undefined ? undefined : String(base)
    );
  }

  static parse(input, base) {
    try {
      return new URL(input, base);
    } catch (ignored) {
      return null;
    }
  }

  static createObjectURL(blob) {
    if (blob === null || typeof blob !== "object" ||
        typeof blob.arrayBuffer !== "function") {
      const error = new TypeError('The "obj" argument must be a Blob');
      error.code = "ERR_INVALID_ARG_TYPE";
      throw error;
    }
    const id = ++objectUrlCounter;
    const url = "blob:jsruntime/" + id.toString(36);
    objectUrls.set(url, blob);
    return url;
  }

  static revokeObjectURL(url) {
    objectUrls.delete(String(url));
  }

  _resetSearchParams() {
    if (this._searchParams !== null) {
      this._searchParams._resetFromString(this.search);
    }
  }

  get href() {
    return native.get(this._handle, FIELDS.href);
  }
  set href(value) {
    if (native.set(this._handle, FIELDS.href, String(value))) {
      this._resetSearchParams();
    }
  }

  get origin() {
    return native.get(this._handle, FIELDS.origin);
  }

  get protocol() {
    return native.get(this._handle, FIELDS.protocol);
  }
  set protocol(value) {
    native.set(this._handle, FIELDS.protocol, String(value));
  }

  get username() {
    return native.get(this._handle, FIELDS.username);
  }
  set username(value) {
    native.set(this._handle, FIELDS.username, String(value));
  }

  get password() {
    return native.get(this._handle, FIELDS.password);
  }
  set password(value) {
    native.set(this._handle, FIELDS.password, String(value));
  }

  get host() {
    return native.get(this._handle, FIELDS.host);
  }
  set host(value) {
    native.set(this._handle, FIELDS.host, String(value));
  }

  get hostname() {
    return native.get(this._handle, FIELDS.hostname);
  }
  set hostname(value) {
    native.set(this._handle, FIELDS.hostname, String(value));
  }

  get port() {
    return native.get(this._handle, FIELDS.port);
  }
  set port(value) {
    native.set(this._handle, FIELDS.port, String(value));
  }

  get pathname() {
    return native.get(this._handle, FIELDS.pathname);
  }
  set pathname(value) {
    native.set(this._handle, FIELDS.pathname, String(value));
  }

  get search() {
    return native.get(this._handle, FIELDS.search);
  }
  set search(value) {
    native.set(this._handle, FIELDS.search, String(value));
    this._resetSearchParams();
  }

  get searchParams() {
    if (this._searchParams === null) {
      const self = this;
      this._searchParams = new URLSearchParams(this.search, function () {
        const text = self._searchParams.toString();
        native.set(self._handle, FIELDS.search, text.length === 0 ? "" : "?" + text);
      });
    }
    return this._searchParams;
  }

  get hash() {
    return native.get(this._handle, FIELDS.hash);
  }
  set hash(value) {
    native.set(this._handle, FIELDS.hash, String(value));
  }

  toJSON() {
    return this.href;
  }

  toString() {
    return this.href;
  }

  get [Symbol.toStringTag]() {
    return "URL";
  }
}

function urlToHttpOptions(url) {
  if (url === null || typeof url !== "object" || typeof url.href !== "string") {
    throw new TypeError('The "url" argument must be an instance of URL');
  }
  const options = {
    protocol: url.protocol,
    hostname: url.hostname,
    hash: url.hash,
    search: url.search,
    pathname: url.pathname,
    path: url.pathname + url.search,
    href: url.href,
  };
  if (url.port !== "") {
    options.port = Number(url.port);
  }
  options.host = url.host;
  options.method = "GET";
  options.headers = {};
  if (url.username !== "" || url.password !== "") {
    options.auth =
      decodeURIComponent(url.username) + ":" + decodeURIComponent(url.password);
  }
  return options;
}

function pathToFileURL(filepath) {
  const path = String(filepath);
  if (path.length === 0) {
    throw new TypeError('The "path" argument must not be empty');
  }
  let resolved = path;
  if (resolved[0] !== "/") {
    resolved = process.cwd() + "/" + resolved;
  }
  let encoded = "";
  for (let i = 0; i < resolved.length; i++) {
    const char = resolved[i];
    if (char === "/") {
      encoded += "/";
    } else if (char === "%") {
      encoded += "%25";
    } else if (char === "#") {
      encoded += "%23";
    } else if (char === "?") {
      encoded += "%3F";
    } else {
      encoded += encodeURIComponent(char);
    }
  }
  return new URL("file://" + encoded);
}

function fileURLToPath(input) {
  let url;
  if (typeof input === "string") {
    url = new URL(input);
  } else if (input instanceof URL) {
    url = input;
  } else {
    throw new TypeError('The "path" argument must be of type string or an instance of URL');
  }
  if (url.protocol !== "file:") {
    const error = new TypeError("The URL must be of scheme file");
    error.code = "ERR_INVALID_URL_SCHEME";
    throw error;
  }
  if (url.hostname !== "" && url.hostname !== "localhost") {
    const error = new TypeError("File URL host must be empty or localhost");
    error.code = "ERR_INVALID_FILE_URL_HOST";
    throw error;
  }
  if (url.pathname.indexOf("%2F") !== -1 || url.pathname.indexOf("%2f") !== -1) {
    const error = new TypeError("File URL path must not include encoded / characters");
    error.code = "ERR_INVALID_FILE_URL_PATH";
    throw error;
  }
  return decodeURIComponent(url.pathname);
}

function domainToASCII(domain) {
  try {
    return punycode.toASCII(String(domain));
  } catch (ignored) {
    return "";
  }
}

function domainToUnicode(domain) {
  try {
    return punycode.toUnicode(String(domain));
  } catch (ignored) {
    return "";
  }
}

Object.defineProperty(globalThis, "URL", {
  value: URL,
  writable: true,
  configurable: true,
  enumerable: false,
});
Object.defineProperty(globalThis, "URLSearchParams", {
  value: URLSearchParams,
  writable: true,
  configurable: true,
  enumerable: false,
});


/* ------------------------------------------------------------------------- */
/* Legacy url.parse / url.format / url.resolve                              */
/* ------------------------------------------------------------------------- */

function parse(input, parseQueryString, slashesDenoteHost) {
  const original = String(input);
  const result = {
    protocol: null,
    slashes: null,
    auth: null,
    host: null,
    port: null,
    hostname: null,
    hash: null,
    search: null,
    query: null,
    pathname: null,
    path: null,
    href: original,
  };
  let rest = original;
  const protocolMatch = rest.match(/^([a-zA-Z][a-zA-Z0-9+.-]*):/);
  if (protocolMatch !== null) {
    result.protocol = protocolMatch[1].toLowerCase() + ":";
    rest = rest.slice(protocolMatch[0].length);
  }
  const hashIndex = rest.indexOf("#");
  if (hashIndex !== -1) {
    result.hash = rest.slice(hashIndex);
    rest = rest.slice(0, hashIndex);
  }
  const searchIndex = rest.indexOf("?");
  if (searchIndex !== -1) {
    result.search = rest.slice(searchIndex);
    rest = rest.slice(0, searchIndex);
  }
  if (rest.slice(0, 2) === "//" ||
      (slashesDenoteHost === true && result.protocol === null &&
       rest.slice(0, 1) !== "/")) {
    if (rest.slice(0, 2) !== "//") {
      rest = "//" + rest;
    }
    result.slashes = true;
    rest = rest.slice(2);
    const slash = rest.indexOf("/");
    let authority = slash === -1 ? rest : rest.slice(0, slash);
    const pathname = slash === -1 ? null : rest.slice(slash);
    const at = authority.lastIndexOf("@");
    if (at !== -1) {
      result.auth = decodeURIComponent(authority.slice(0, at));
      authority = authority.slice(at + 1);
    }
    result.host = authority;
    if (authority.slice(0, 1) === "[") {
      const end = authority.indexOf("]");
      result.hostname = authority.slice(0, end + 1);
      if (authority.charAt(end + 1) === ":") {
        result.port = authority.slice(end + 2);
      }
    } else {
      const colon = authority.lastIndexOf(":");
      if (colon !== -1 && authority.indexOf(":") === colon) {
        result.hostname = authority.slice(0, colon);
        result.port = authority.slice(colon + 1);
      } else {
        result.hostname = authority;
      }
    }
    rest = pathname === null ? "" : pathname;
  }
  result.pathname = rest === "" ? (result.host !== null ? "/" : null) : rest;
  result.path = result.pathname === null
    ? null
    : result.pathname + (result.search !== null ? result.search : "");
  if (result.search === null) {
    result.query = parseQueryString === true
      ? require("node:querystring").parse("") : null;
  } else if (parseQueryString === true) {
    result.query = require("node:querystring").parse(result.search.slice(1));
  } else {
    result.query = result.search.slice(1);
  }
  return result;
}

function format(urlObject) {
  if (typeof urlObject === "string") {
    return urlObject;
  }
  if (urlObject instanceof URL) {
    return urlObject.href;
  }
  const object = urlObject || {};
  let href = "";
  if (object.protocol) {
    href += object.protocol;
  }
  if (object.slashes === true || object.host || object.hostname) {
    href += "//";
  }
  if (object.auth) {
    href += object.auth + "@";
  }
  if (object.host) {
    href += object.host;
  } else if (object.hostname) {
    href += object.hostname;
    if (object.port) {
      href += ":" + object.port;
    }
  }
  href += object.pathname || "";
  if (object.search) {
    href += object.search;
  } else if (object.query && typeof object.query === "object") {
    const queryString = require("node:querystring").stringify(object.query);
    if (queryString) {
      href += "?" + queryString;
    }
  }
  if (object.hash) {
    href += object.hash;
  }
  return href;
}

function splitPathSuffix(value) {
  const match = String(value).match(/^([^?#]*)([?#].*)?$/);
  return { path: match[1], suffix: match[2] || "" };
}

function resolve(from, to) {
  const target = String(to);
  if (/^[a-zA-Z][a-zA-Z0-9+.-]*:/.test(target) ||
      target.slice(0, 2) === "//") {
    return target;
  }
  const base = String(from);
  if (/^[a-zA-Z][a-zA-Z0-9+.-]*:/.test(base)) {
    try {
      return new URL(target, base).href;
    } catch (ignored) {
      /* fall through to path resolution */
    }
  }
  const path = require("node:path");
  const baseParts = splitPathSuffix(base);
  const targetParts = splitPathSuffix(target);
  const resolved = path.posix.resolve(path.posix.dirname(baseParts.path), targetParts.path);
  return resolved + targetParts.suffix;
}

function resolveObject(from, to) {
  return parse(resolve(from, to));
}


if (typeof URLSearchParams === "function") {
  Object.defineProperty(URLSearchParams.prototype, Symbol.toStringTag, {
    value: "URLSearchParams", configurable: true, enumerable: false,
  });
}

module.exports = {
  URL: URL,
  URLSearchParams: URLSearchParams,
  urlToHttpOptions: urlToHttpOptions,
  pathToFileURL: pathToFileURL,
  fileURLToPath: fileURLToPath,
  domainToASCII: domainToASCII,
  domainToUnicode: domainToUnicode,
  parse: parse,
  format: format,
  resolve: resolve,
  resolveObject: resolveObject,
  getObjectUrlBlob: function (url) {
    return objectUrls.get(String(url));
  },
};
