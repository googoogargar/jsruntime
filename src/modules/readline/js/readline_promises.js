// node:readline/promises — promise-based readline interface.
"use strict";

const readline = require("node:readline");

class Interface {
  constructor(input, output, completer, terminal) {
    this._interface = readline.createInterface(input, output, completer, terminal);
  }

  question(query, options) {
    const signal = options !== null && options !== undefined
      ? options.signal
      : undefined;
    return new Promise((resolve, reject) => {
      let settled = false;
      function abortListener() {
        if (settled) {
          return;
        }
        settled = true;
        const error = new Error("The operation was aborted");
        error.name = "AbortError";
        error.code = "ABORT_ERR";
        reject(error);
      }
      if (signal !== undefined) {
        if (signal.aborted) {
          abortListener();
          return;
        }
        signal.addEventListener("abort", abortListener, { once: true });
      }
      this._interface.question(String(query), (answer) => {
        if (settled) {
          return;
        }
        settled = true;
        if (signal !== undefined) {
          signal.removeEventListener("abort", abortListener);
        }
        resolve(answer);
      });
    });
  }

  close() {
    return this._interface.close();
  }

  on(event, listener) {
    this._interface.on(event, listener);
    return this;
  }

  once(event, listener) {
    this._interface.once(event, listener);
    return this;
  }

  addListener(event, listener) {
    return this.on(event, listener);
  }

  off(event, listener) {
    if (typeof this._interface.off === "function") {
      this._interface.off(event, listener);
    }
    return this;
  }

  setPrompt(prompt) {
    if (typeof this._interface.setPrompt === "function") {
      this._interface.setPrompt(prompt);
    }
    return this;
  }

  prompt() {
    this._interface.prompt();
    return this;
  }

  [Symbol.asyncIterator]() {
    return this._interface[Symbol.asyncIterator]();
  }
}

function createInterface(input, output, completer, terminal) {
  return new Interface(input, output, completer, terminal);
}

module.exports = {
  Interface: Interface,
  createInterface: createInterface,
};
