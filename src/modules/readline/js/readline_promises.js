// node:readline/promises — promise-based readline interface.
"use strict";

const readline = require("node:readline");

class Interface {
  constructor(input, output, completer, terminal) {
    this._interface = readline.createInterface(input, output, completer, terminal);
  }

  question(query) {
    return new Promise((resolve) => {
      this._interface.question(String(query), resolve);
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
