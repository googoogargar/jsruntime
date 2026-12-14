// node:readline/promises — promise-based readline interface.
"use strict";
const { Interface: CallbackInterface, createInterface: createCallbackInterface } = require("node:readline");

class Interface extends CallbackInterface {
  question(query, options) {
    const self = this;
    return new Promise(function (resolve) {
      CallbackInterface.prototype.question.call(self, query, function (answer) {
        resolve(answer);
      }, options);
    });
  }
}

function createInterface(options) {
  if (options !== null && typeof options === "object" &&
      options.input !== undefined) {
    return new Interface(options.input, options.output, options.terminal);
  }
  return new Interface(options, undefined, undefined);
}

module.exports = { Interface: Interface, createInterface: createInterface };
