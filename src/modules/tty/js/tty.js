// node:tty — degraded TTY support (mobile stdio is never a terminal).
"use strict";

const { EventEmitter } = require("node:events");

function isatty() {
  return false;
}

class ReadStream extends EventEmitter {
  constructor(fd, options) {
    super();
    this.fd = fd;
    this.isTTY = false;
    this.readable = true;
    this._raw = false;
    this._options = options || {};
  }

  setRawMode(mode) {
    this._raw = mode === true;
    return this;
  }

  isRaw() {
    return this._raw;
  }

  isPaused() {
    return false;
  }

  setEncoding() {
    return this;
  }

  pause() {
    return this;
  }

  resume() {
    return this;
  }

  destroy() {
    this.readable = false;
    this.emit("close");
  }
}

class WriteStream extends EventEmitter {
  constructor(fd, options) {
    super();
    this.fd = fd;
    this.isTTY = false;
    this.writable = true;
    this.columns = 80;
    this.rows = 24;
    this._options = options || {};
  }

  getWindowSize() {
    return [this.columns, this.rows];
  }

  getColorDepth() {
    return 1;
  }

  hasColors() {
    return false;
  }

  write(chunk) {
    return true;
  }

  end() {
    this.writable = false;
    this.emit("finish");
  }

  destroy() {
    this.writable = false;
    this.emit("close");
  }

  clearLine() {
    return false;
  }

  clearScreenDown() {
    return false;
  }

  cursorTo() {
    return false;
  }

  moveCursor() {
    return false;
  }
}

module.exports = {
  isatty: isatty,
  ReadStream: ReadStream,
  WriteStream: WriteStream,
  /* Node's deprecated alias, retained for compatibility. */
  Stream: WriteStream,
};
