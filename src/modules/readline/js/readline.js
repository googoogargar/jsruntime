// node:readline — line-oriented interface with observable Node behaviour.
"use strict";

const { EventEmitter } = require("node:events");

class Interface extends EventEmitter {
  constructor(input, output, terminal) {
    super();
    this.input = input;
    this.output = output;
    this.terminal = terminal === true;
    this._buffer = "";
    this._closed = false;
    this._prompt = "> ";
    this._line = "";
    const self = this;
    this._onData = function (chunk) {
      self._buffer += String(chunk);
      self._process();
    };
    this._onEnd = function () {
      self.close();
    };
    if (input !== null && typeof input.on === "function") {
      input.on("data", this._onData);
      input.on("end", this._onEnd);
    }
  }

  _process() {
    let index;
    while (!this._closed && (index = this._buffer.indexOf("\n")) !== -1) {
      let line = this._buffer.slice(0, index);
      this._buffer = this._buffer.slice(index + 1);
      if (line.endsWith("\r")) {
        line = line.slice(0, -1);
      }
      this.emit("line", line);
    }
  }

  question(query, callback) {
    this._prompt = String(query);
    if (this.output !== null && this.output !== undefined && typeof this.output.write === "function") {
      this.output.write(this._prompt);
    }
    if (typeof callback === "function") {
      this.once("line", callback);
    }
  }

  getPrompt() {
    return this._prompt;
  }

  prompt() {
    if (this.output !== null && this.output !== undefined && typeof this.output.write === "function") {
      this.output.write(this._prompt);
    }
  }

  setPrompt(prompt) {
    this._prompt = String(prompt);
  }

  write(data) {
    if (this.output !== null && this.output !== undefined && typeof this.output.write === "function") {
      this.output.write(String(data));
    }
  }

  pause() {
    if (this.input !== null && typeof this.input.pause === "function") {
      this.input.pause();
    }
    this.emit("pause");
    return this;
  }

  resume() {
    if (this.input !== null && typeof this.input.resume === "function") {
      this.input.resume();
    }
    this.emit("resume");
    return this;
  }

  close() {
    if (this._closed) {
      return;
    }
    this._closed = true;
    if (this.input !== null && typeof this.input.removeListener === "function") {
      this.input.removeListener("data", this._onData);
      this.input.removeListener("end", this._onEnd);
    }
    this.emit("close");
  }

  [Symbol.asyncIterator]() {
    const self = this;
    return {
      next() {
        return new Promise(function (resolve) {
          function cleanup() {
            self.removeListener("line", onLine);
            self.removeListener("close", onClose);
          }
          function onLine(line) {
            cleanup();
            resolve({ value: line, done: false });
          }
          function onClose() {
            cleanup();
            resolve({ value: undefined, done: true });
          }
          self.once("line", onLine);
          self.once("close", onClose);
        });
      },
      [Symbol.asyncIterator]() {
        return this;
      },
    };
  }
}

function createInterface(input, output, completer, terminal) {
  if (input !== null && typeof input === "object" && input.input !== undefined) {
    return new Interface(input.input, input.output, input.terminal);
  }
  return new Interface(input, output, terminal);
}

function outputStream(stream) {
  if (stream !== null && stream !== undefined && typeof stream.write === "function") {
    return stream;
  }
  return require("node:process").stdout;
}

function clearLine(stream, direction) {
  const output = outputStream(stream);
  const code = direction < 0 ? "\u001b[1K" : direction > 0 ? "\u001b[0K" : "\u001b[2K";
  output.write(code);
  return true;
}

function clearScreenDown(stream) {
  outputStream(stream).write("\u001b[0J");
  return true;
}

function cursorTo(stream, x, y) {
  const output = outputStream(stream);
  const column = Number(x === undefined ? 0 : x);
  const row = Number(y === undefined ? 0 : y);
  output.write("\u001b[" + (row + 1) + ";" + (column + 1) + "H");
  return true;
}

function moveCursor(stream, dx, dy) {
  const output = outputStream(stream);
  let code = "";
  if (dy < 0) {
    code += "\u001b[" + -dy + "A";
  } else if (dy > 0) {
    code += "\u001b[" + dy + "B";
  }
  if (dx < 0) {
    code += "\u001b[" + -dx + "D";
  } else if (dx > 0) {
    code += "\u001b[" + dx + "C";
  }
  output.write(code);
  return true;
}


const KEY_NAMES = {
  "\r": "return",
  "\n": "enter",
  "\t": "tab",
  "\b": "backspace",
  "\x7f": "backspace",
  " ": "space",
  "\x1b": "escape",
};

function emitKeypressEvents(stream, iface) {
  if (stream === null || stream === undefined ||
      typeof stream.on !== "function") {
    return;
  }
  if (stream.__jsrtKeypressAttached === true) {
    return;
  }
  stream.__jsrtKeypressAttached = true;
  stream.on("data", function (chunk) {
    const text = Buffer.isBuffer(chunk) ? chunk.toString("utf8") : String(chunk);
    for (let i = 0; i < text.length; i++) {
      const character = text[i];
      const code = character.charCodeAt(0);
      const name = KEY_NAMES[character] !== undefined
        ? KEY_NAMES[character]
        : code >= 32 && code !== 127 ? character : "undefined";
      const key = {
        sequence: character,
        name: name,
        ctrl: code < 32,
        meta: false,
        shift: false,
      };
      stream.emit("keypress", character, key);
      if (iface !== undefined && iface !== null &&
          typeof iface.emit === "function") {
        iface.emit("keypress", character, key);
      }
    }
  });
}

module.exports = {
  Interface: Interface,
  createInterface: createInterface,
  clearLine: clearLine,
  clearScreenDown: clearScreenDown,
  cursorTo: cursorTo,
  moveCursor: moveCursor,
  emitKeypressEvents: emitKeypressEvents,
};
