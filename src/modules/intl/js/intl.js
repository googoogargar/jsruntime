// node:intl — Intl built-ins and text decoding/encoding through JNI.
//
// Formatting, collation and charset conversion use the platform (Java/ART)
// implementation; no ICU data is bundled. Implemented subset: Collator,
// NumberFormat, DateTimeFormat, Locale, PluralRules, RelativeTimeFormat,
// ListFormat, DisplayNames and Segmenter.
"use strict";

const native = globalThis.__jsrt_intl;
const { Buffer } = require("node:buffer");
const util = require("node:util");

const CHARSETS = {
  "utf-8": "UTF-8",
  utf8: "UTF-8",
  utf16le: "UTF-16LE",
  ucs2: "UTF-16LE",
  "ucs-2": "UTF-16LE",
  "utf-16le": "UTF-16LE",
  "utf-16be": "UTF-16BE",
  utf16be: "UTF-16BE",
  "utf-16": "UTF-16",
  utf16: "UTF-16",
  "iso-8859-1": "ISO-8859-1",
  latin1: "ISO-8859-1",
  binary: "ISO-8859-1",
  "us-ascii": "US-ASCII",
  ascii: "US-ASCII",
  "windows-1252": "windows-1252",
  shift_jis: "Shift_JIS",
  gbk: "GBK",
  big5: "Big5",
  "euc-jp": "EUC-JP",
  "euc-kr": "EUC-KR",
  "koi8-r": "KOI8-R",
};

function charsetFor(encoding) {
  const key = String(encoding === undefined ? "utf-8" : encoding).toLowerCase();
  return CHARSETS[key] !== undefined ? CHARSETS[key] : String(encoding);
}

function firstLocale(locales) {
  if (typeof locales === "string") return locales;
  if (Array.isArray(locales) && locales.length > 0) return String(locales[0]);
  return "";
}

function localeList(locales) {
  if (locales === undefined || locales === null) return [];
  return Array.isArray(locales) ? locales.map(String) : [String(locales)];
}

function optionsMap(options) {
  return options !== null && typeof options === "object" ? options : {};
}

class Collator {
  constructor(locales, options) {
    const opts = optionsMap(options);
    this._locale = firstLocale(locales);
    this._sensitivity = opts.sensitivity !== undefined ? String(opts.sensitivity) : "variant";
    this._numeric = opts.numeric === true;
    this._ignorePunctuation = opts.ignorePunctuation === true;
    this._base = this._sensitivity === "base";
    this.compare = this.compare.bind(this);
  }
  compare(left, right) {
    return native.compare(String(left), String(right), this._locale, this._base);
  }
  resolvedOptions() {
    return {
      locale: this._locale || "en",
      usage: "sort",
      sensitivity: this._sensitivity,
      ignorePunctuation: this._ignorePunctuation,
      numeric: this._numeric,
      caseFirst: "false",
      collation: "default",
    };
  }
  static supportedLocalesOf(locales) {
    return localeList(locales);
  }
}

class NumberFormat {
  constructor(locales, options) {
    const opts = optionsMap(options);
    this._locale = firstLocale(locales);
    this._style = opts.style !== undefined ? String(opts.style) : "decimal";
    this._currency = opts.currency !== undefined ? String(opts.currency) : "";
    this._min = opts.minimumFractionDigits === undefined ? -1 : Number(opts.minimumFractionDigits);
    this._max = opts.maximumFractionDigits === undefined ? -1 : Number(opts.maximumFractionDigits);
    this._grouping = opts.useGrouping !== false;
    this.format = this.format.bind(this);
  }
  format(value) {
    return native.formatNumber(
      Number(value),
      this._locale,
      this._style,
      this._min,
      this._max,
      this._grouping,
      this._currency
    );
  }
  formatToParts(value) {
    return [{ type: "literal", value: this.format(value) }];
  }
  resolvedOptions() {
    const defaults = this._style === "currency" || this._style === "percent" ? 2 : { min: 0, max: 3 };
    const currencyDefaults = this._style === "percent" ? 0 : 2;
    const options = {
      locale: this._locale || "en",
      numberingSystem: "latn",
      style: this._style,
      minimumIntegerDigits: 1,
      minimumFractionDigits: this._min >= 0 ? this._min : this._style === "decimal" ? defaults.min : currencyDefaults,
      maximumFractionDigits: this._max >= 0 ? this._max : this._style === "decimal" ? defaults.max : currencyDefaults,
      useGrouping: this._grouping,
      notation: "standard",
      signDisplay: "auto",
      roundingMode: "halfExpand",
    };
    if (this._style === "currency") {
      options.currency = this._currency;
      options.currencyDisplay = "symbol";
    }
    return options;
  }
  static supportedLocalesOf(locales) {
    return localeList(locales);
  }
}

class DateTimeFormat {
  constructor(locales, options) {
    const opts = optionsMap(options);
    this._locale = firstLocale(locales);
    this._timeZone = opts.timeZone !== undefined ? String(opts.timeZone) : "";
    this._dateStyle = opts.dateStyle !== undefined ? String(opts.dateStyle) : "";
    this._timeStyle = opts.timeStyle !== undefined ? String(opts.timeStyle) : "";
    const fields = [];
    const names = ["era", "year", "month", "day", "weekday", "hour", "minute", "second"];
    for (let i = 0; i < names.length; i++) {
      if (opts[names[i]] !== undefined) fields.push(names[i] + ":" + String(opts[names[i]]));
    }
    if (opts.hour12 !== undefined) fields.push("hour12:" + String(opts.hour12 === true));
    if (opts.timeZoneName !== undefined) fields.push("timeZoneName:" + String(opts.timeZoneName));
    this._fields = fields.join(",");
    if (this._dateStyle === "" && this._timeStyle === "" && this._fields === "") {
      this._dateStyle = "short";
      this._fields = "year:numeric,month:numeric,day:numeric";
    }
    this._hour12 = opts.hour12;
    this.format = this.format.bind(this);
  }
  format(date) {
    const milliseconds = date === undefined ? Date.now() : date instanceof Date ? date.getTime() : Number(date);
    return native.formatDate(milliseconds, this._locale, this._timeZone, this._dateStyle, this._timeStyle, this._fields);
  }
  formatToParts(date) {
    const milliseconds =
      date === undefined ? Date.now() : date instanceof Date ? date.getTime() : Number(date);
    const json = native.formatParts(
      milliseconds,
      this._locale,
      this._timeZone,
      this._dateStyle,
      this._timeStyle,
      this._fields
    );
    return JSON.parse(json);
  }
  resolvedOptions() {
    const options = {
      locale: this._locale || "en",
      calendar: "gregory",
      numberingSystem: "latn",
      timeZone: this._timeZone || "UTC",
    };
    if (this._dateStyle !== "") options.dateStyle = this._dateStyle;
    if (this._timeStyle !== "") options.timeStyle = this._timeStyle;
    return options;
  }
  static supportedLocalesOf(locales) {
    return localeList(locales);
  }
}

class Locale {
  constructor(tag, options) {
    this._tag = String(tag);
    this._options = optionsMap(options);
  }
  toString() {
    return this._tag;
  }
  get language() {
    return this._options.language !== undefined ? String(this._options.language) : this._tag.split("-")[0].toLowerCase();
  }
  get region() {
    const parts = this._tag.split("-");
    for (let i = 1; i < parts.length; i++) {
      if (/^([A-Za-z]{2}|[0-9]{3})$/.test(parts[i])) return parts[i].toUpperCase();
    }
    return undefined;
  }
  get script() {
    const parts = this._tag.split("-");
    for (let i = 1; i < parts.length; i++) {
      if (/^[A-Za-z]{4}$/.test(parts[i])) return parts[i][0].toUpperCase() + parts[i].slice(1).toLowerCase();
    }
    return undefined;
  }
  get baseName() {
    const parts = this._tag.split("-");
    const out = [];
    for (const part of parts) {
      if (part.length === 1 || (part.indexOf("-u-") !== -1)) {
        break;
      }
      if (/^[A-Za-z]{2,8}$|^[0-9]{3}$/.test(part) && !/^[A-Za-z]{5,8}$/.test(part)) {
        out.push(part);
      } else if (/^[A-Za-z]{4}$/.test(part) && out.length > 0) {
        out.push(part);
      }
    }
    if (out.length === 0) {
      out.push(parts[0]);
    }
    return out.join("-");
  }
  maximize() {
    const base = this.baseName;
    return new Locale(base, this._options);
  }
  minimize() {
    const base = this.baseName;
    const parts = base.split("-");
    return new Locale(parts[0], this._options);
  }
  static supportedLocalesOf(locales) {
    return localeList(locales);
  }
}

class PluralRules {
  constructor(locales, options) {
    const opts = optionsMap(options);
    this._locale = firstLocale(locales);
    this._type = opts.type !== undefined ? String(opts.type) : "cardinal";
  }
  select(value) {
    const number = Math.abs(Number(value));
    if (this._type === "ordinal") {
      const mod100 = number % 100;
      const mod10 = number % 10;
      if (mod10 === 1 && mod100 !== 11) return "one";
      if (mod10 === 2 && mod100 !== 12) return "two";
      if (mod10 === 3 && mod100 !== 13) return "few";
      return "other";
    }
    return number === 1 ? "one" : "other";
  }
  resolvedOptions() {
    return {
      locale: this._locale || "en",
      type: this._type,
      pluralCategories: this._type === "ordinal" ? ["one", "two", "few", "other"] : ["one", "other"],
    };
  }
  static supportedLocalesOf(locales) {
    return localeList(locales);
  }
}

class RelativeTimeFormat {
  constructor(locales, options) {
    const opts = optionsMap(options);
    this._locale = firstLocale(locales);
    this._numeric = opts.numeric !== undefined ? String(opts.numeric) : "always";
    this._style = opts.style !== undefined ? String(opts.style) : "long";
  }
  format(value, unit) {
    const number = Number(value);
    const absolute = Math.abs(number);
    const name = String(unit);
    const text = absolute === 1 ? "1 " + name : String(absolute) + " " + name + "s";
    return number < 0 ? text + " ago" : "in " + text;
  }
  formatToParts(value, unit) {
    return [{ type: "literal", value: this.format(value, unit) }];
  }
  resolvedOptions() {
    return { locale: this._locale || "en", style: this._style, numeric: this._numeric };
  }
  static supportedLocalesOf(locales) {
    return localeList(locales);
  }
}

class ListFormat {
  constructor(locales, options) {
    const opts = optionsMap(options);
    this._locale = firstLocale(locales);
    this._type = opts.type !== undefined ? String(opts.type) : "conjunction";
    this._style = opts.style !== undefined ? String(opts.style) : "long";
  }
  format(list) {
    const items = Array.from(list).map(String);
    if (items.length === 0) return "";
    if (items.length === 1) return items[0];
    return items.slice(0, -1).join(", ") + (this._type === "disjunction" ? " or " : " and ") + items[items.length - 1];
  }
  formatToParts(list) {
    return [{ type: "literal", value: this.format(list) }];
  }
  resolvedOptions() {
    return { locale: this._locale || "en", type: this._type, style: this._style };
  }
  static supportedLocalesOf(locales) {
    return localeList(locales);
  }
}

class DisplayNames {
  constructor(locales, options) {
    const opts = optionsMap(options);
    this._locale = firstLocale(locales);
    this._type = opts.type !== undefined ? String(opts.type) : "language";
    this._style = opts.style !== undefined ? String(opts.style) : "long";
  }
  of(code) {
    return String(code);
  }
  resolvedOptions() {
    return { locale: this._locale || "en", type: this._type, style: this._style };
  }
  static supportedLocalesOf(locales) {
    return localeList(locales);
  }
}

class Segmenter {
  constructor(locales, options) {
    const opts = optionsMap(options);
    this._locale = firstLocale(locales);
    this._granularity = opts.granularity !== undefined ? String(opts.granularity) : "grapheme";
  }
  segment(value) {
    const text = String(value);
    const output = [];
    if (this._granularity === "word") {
      const matches = text.match(/\s+|[^\s]+/g) || [];
      let index = 0;
      for (let i = 0; i < matches.length; i++) {
        output.push({ segment: matches[i], index: index, isWordLike: /\S/.test(matches[i]) });
        index += matches[i].length;
      }
      return output;
    }
    for (let index = 0; index < text.length; ) {
      const codePoint = text.codePointAt(index);
      const size = codePoint > 0xffff ? 2 : 1;
      output.push({ segment: text.slice(index, index + size), index: index });
      index += size;
    }
    return output;
  }
  resolvedOptions() {
    return { locale: this._locale || "en", granularity: this._granularity };
  }
  static supportedLocalesOf(locales) {
    return localeList(locales);
  }
}

function getCanonicalLocales(locales) {
  const list = localeList(locales);
  const output = [];
  for (let i = 0; i < list.length; i++) {
    const tag = list[i].trim();
    if (!/^[A-Za-z]{2,3}(-[A-Za-z0-9]{2,8})*$/.test(tag)) {
      const error = new RangeError("Incorrect locale information provided");
      error.code = "ERR_INVALID_LANGUAGE_TAG";
      throw error;
    }
    output.push(tag);
  }
  return output;
}

class TextDecoder {
  constructor(encoding, options) {
    options = optionsMap(options);
    this.encoding = String(encoding === undefined ? "utf-8" : encoding).toLowerCase();
    this.fatal = options.fatal === true;
    this.ignoreBOM = options.ignoreBOM === true;
  }
  decode(input) {
    let bytes;
    if (input === undefined) bytes = new Uint8Array(0);
    else if (ArrayBuffer.isView(input)) bytes = input;
    else if (input instanceof ArrayBuffer) bytes = new Uint8Array(input);
    else throw new TypeError("The input must be an ArrayBuffer or an ArrayBuffer view");
    return native.decode(bytes, charsetFor(this.encoding), this.fatal, this.ignoreBOM);
  }
}

class TextEncoder {
  constructor() {
    this.encoding = "utf-8";
  }
  encode(input) {
    return Buffer.from(native.encode(String(input === undefined ? "" : input), "UTF-8"));
  }
  encodeInto(source, destination) {
    const text = String(source);
    const bytes = Buffer.from(native.encode(text, "UTF-8"));
    const written = Math.min(bytes.length, destination.length);
    destination.set(bytes.subarray(0, written));
    let read = 0;
    let used = 0;
    while (read < text.length) {
      const size = text.codePointAt(read) > 0xffff ? 2 : 1;
      const next = Buffer.byteLength(text.slice(read, read + size), "utf8");
      if (used + next > written) break;
      used += next;
      read += size;
    }
    return { read: read, written: written };
  }
}

function transcode(source, fromEncoding, toEncoding) {
  if (!(source instanceof Uint8Array)) {
    const error = new TypeError('The "source" argument must be a Buffer or Uint8Array');
    error.code = "ERR_INVALID_ARG_TYPE";
    throw error;
  }
  return Buffer.from(
    native.transcode(
      source,
      charsetFor(fromEncoding === undefined ? "utf-8" : fromEncoding),
      charsetFor(toEncoding === undefined ? "utf-8" : toEncoding)
    )
  );
}


function intlCallable(Ctor) {
  const proxy = new Proxy(Ctor, {
    apply: function (target, thisArg, args) { return new target(...args); },
  });
  return proxy;
}

const Intl = {
  Collator: intlCallable(Collator),
  NumberFormat: intlCallable(NumberFormat),
  DateTimeFormat: intlCallable(DateTimeFormat),
  Locale: intlCallable(Locale),
  PluralRules: intlCallable(PluralRules),
  RelativeTimeFormat: intlCallable(RelativeTimeFormat),
  ListFormat: intlCallable(ListFormat),
  DisplayNames: intlCallable(DisplayNames),
  Segmenter: intlCallable(Segmenter),
  getCanonicalLocales: getCanonicalLocales,
};

Object.defineProperty(globalThis, "Intl", {
  value: Intl,
  writable: true,
  configurable: true,
  enumerable: false,
});
Object.defineProperty(globalThis, "TextDecoder", {
  value: TextDecoder,
  writable: true,
  configurable: true,
  enumerable: false,
});
Object.defineProperty(globalThis, "TextEncoder", {
  value: TextEncoder,
  writable: true,
  configurable: true,
  enumerable: false,
});

Object.defineProperty(util, "TextDecoder", {
  value: TextDecoder,
  writable: true,
  configurable: true,
  enumerable: true,
});
Object.defineProperty(util, "TextEncoder", {
  value: TextEncoder,
  writable: true,
  configurable: true,
  enumerable: true,
});
Object.defineProperty(Buffer, "transcode", {
  value: transcode,
  writable: true,
  configurable: true,
  enumerable: false,
});
const bufferModule = require("node:buffer");
Object.defineProperty(bufferModule, "transcode", {
  value: transcode,
  writable: true,
  configurable: true,
  enumerable: true,
});

module.exports = {
  Intl: Intl,
  TextDecoder: TextDecoder,
  TextEncoder: TextEncoder,
  transcode: transcode,
};
