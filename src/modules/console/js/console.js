// node:console — Console implementation (internal observable behaviour).
"use strict";

const util = require("node:util");

function formatArgs(indent, args) {
  if (args.length === 0) {
    return indent;
  }
  return indent + util.format.apply(util, args);
}

class Console {
  constructor(stdout, stderr, ignoreErrors) {
    if (stdout === undefined || stdout === null || typeof stdout.write !== "function") {
      throw new TypeError('The "stdout" option must be a writable stream');
    }
    this._stdout = stdout;
    this._stderr =
      stderr !== undefined && stderr !== null && typeof stderr.write === "function"
        ? stderr
        : stdout;
    this._ignoreErrors = ignoreErrors === true;
    this._indent = "";
    this._times = Object.create(null);
    this._counts = Object.create(null);
  }

  _write(stream, text) {
    try {
      stream.write(text + "\n");
    } catch (error) {
      if (!this._ignoreErrors) {
        throw error;
      }
    }
  }

  log() {
    this._write(this._stdout, formatArgs(this._indent, arguments));
  }

  info() {
    this.log.apply(this, arguments);
  }

  debug() {
    this.log.apply(this, arguments);
  }

  warn() {
    this._write(this._stderr, formatArgs(this._indent, arguments));
  }

  error() {
    this._write(this._stderr, formatArgs(this._indent, arguments));
  }

  dir(object, options) {
    this._write(this._stdout, this._indent + util.inspect(object, options));
  }

  trace() {
    const message = util.format.apply(util, arguments);
    const error = new Error(message === "" ? "Trace" : "Trace: " + message);
    /* QuickJS stack traces contain only frames, so print the message first. */
    const header = error.name + ": " + error.message;
    this._write(
      this._stderr,
      this._indent + header + (error.stack ? "\n" + error.stack : "")
    );
  }

  assert(value) {
    if (value) {
      return;
    }
    const args = Array.prototype.slice.call(arguments, 1);
    const message = args.length > 0 ? ": " + util.format.apply(util, args) : "";
    this._write(this._stderr, this._indent + "Assertion failed" + message);
  }

  count(label) {
    const key = label === undefined ? "default" : String(label);
    this._counts[key] = (this._counts[key] || 0) + 1;
    this._write(this._stdout, this._indent + key + ": " + this._counts[key]);
  }

  countReset(label) {
    const key = label === undefined ? "default" : String(label);
    delete this._counts[key];
  }

  time(label) {
    const key = label === undefined ? "default" : String(label);
    this._times[key] = Date.now();
  }

  timeLog(label) {
    const key = label === undefined ? "default" : String(label);
    if (this._times[key] === undefined) {
      return;
    }
    const elapsed = Date.now() - this._times[key];
    const args = Array.prototype.slice.call(arguments, 1);
    this._write(
      this._stdout,
      this._indent + key + ": " + elapsed + "ms" + (args.length ? " " + util.format.apply(util, args) : "")
    );
  }

  timeEnd(label) {
    const key = label === undefined ? "default" : String(label);
    if (this._times[key] === undefined) {
      return;
    }
    const elapsed = Date.now() - this._times[key];
    delete this._times[key];
    this._write(this._stdout, this._indent + key + ": " + elapsed + "ms");
  }

  group() {
    if (arguments.length > 0) {
      this.log.apply(this, arguments);
    }
    this._indent += "  ";
  }

  groupCollapsed() {
    this.group.apply(this, arguments);
  }

  groupEnd() {
    if (this._indent.length >= 2) {
      this._indent = this._indent.slice(0, this._indent.length - 2);
    }
  }

  clear() {
    this._stdout.write("\u001b[2J\u001b[H");
  }

  timeStamp() {
    /* no-op: performance marks are not emitted by this runtime */
  }

  profile() {
    /* no-op: V8 profiling is unavailable */
  }

  profileEnd() {
    /* no-op */
  }

  dirxml() {
    return this.log.apply(this, arguments);
  }

  table(data) {
    this._write(this._stdout, this._indent + formatTable(data));
  }
}

function formatTable(data) {
  if (!Array.isArray(data) || data.length === 0) {
    return util.inspect(data);
  }
  const util = require("node:util");
  const keys = [];
  const values = [];
  for (let i = 0; i < data.length; i++) {
    const item = data[i];
    const row = [];
    if (item !== null && typeof item === "object" && !Array.isArray(item)) {
      for (const key of Object.keys(item)) {
        if (keys.indexOf(key) === -1) {
          keys.push(key);
        }
      }
      for (const key of keys) {
        row.push(item[key] === undefined ? "undefined" : util.inspect(item[key]));
      }
    } else {
      row.push(util.inspect(item));
    }
    values.push(row);
  }
  const headers = keys.length > 0 ? ["(index)"].concat(keys) : ["(index)", "Values"];
  const widths = headers.map(function (header) { return header.length; });
  for (let i = 0; i < values.length; i++) {
    const cells = keys.length > 0
      ? [String(i)].concat(values[i])
      : [String(i), values[i][0]];
    for (let j = 0; j < cells.length && j < headers.length; j++) {
      if (cells[j].length > widths[j]) {
        widths[j] = cells[j].length;
      }
    }
  }
  const border = function (left, middle, right, fill) {
    return left + widths.map(function (width) {
      return fill.repeat(width + 2);
    }).join(middle) + right;
  };
  const line = function (cells) {
    return "│" + cells.map(function (cell, index) {
      const padding = " ".repeat(widths[index] - cell.length);
      const numeric = /^-?\d+(?:\.\d+)?n?$/.test(cell);
      return numeric ? " " + padding + cell + " " : " " + cell + padding + " ";
    }).join("│") + "│";
  };
  const lines = [border("┌", "┬", "┐", "─"), line(headers),
                 border("├", "┼", "┤", "─")];
  for (let i = 0; i < values.length; i++) {
    const cells = keys.length > 0
      ? [String(i)].concat(values[i])
      : [String(i), values[i][0]];
    lines.push(line(cells));
  }
  lines.push(border("└", "┴", "┘", "─"));
  return lines.join("\n");
}

const consoleInstance = new Console(process.stdout, process.stderr, false);
consoleInstance.Console = Console;

Object.defineProperty(globalThis, "console", {
  value: consoleInstance,
  writable: true,
  configurable: true,
  enumerable: false,
});

module.exports = consoleInstance;
