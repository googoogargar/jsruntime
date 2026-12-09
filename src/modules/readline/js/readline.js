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

function clearLine() {
  return false;
}
function clearScreenDown() {
  return false;
}
function cursorTo() {
  return false;
}
function moveCursor() {
  return false;
}

module.exports = {
  Interface: Interface,
  createInterface: createInterface,
  clearLine: clearLine,
  clearScreenDown: clearScreenDown,
  cursorTo: cursorTo,
  moveCursor: moveCursor,
};
