// node:domain — legacy error domains (Node.js-compatible core behaviour).
"use strict";

const EventEmitter = require("node:events");
const stack = [];

class Domain extends EventEmitter {
  constructor() {
    super();
    this.members = [];
  }

  enter() {
    stack.push(this);
  }

  exit() {
    const index = stack.lastIndexOf(this);
    if (index !== -1) {
      stack.splice(index, 1);
    }
  }

  run(fn) {
    if (typeof fn !== "function") {
      throw new TypeError('The "fn" argument must be of type function');
    }
    const args = Array.prototype.slice.call(arguments, 1);
    this.enter();
    let result;
    try {
      result = fn.apply(this, args);
    } catch (error) {
      this._routeError(error);
    } finally {
      this.exit();
    }
    return result;
  }

  _routeError(error) {
    if (this.listenerCount("error") > 0) {
      this.emit("error", error);
      return;
    }
    throw error;
  }

  bind(fn) {
    if (typeof fn !== "function") {
      throw new TypeError('The "fn" argument must be of type function');
    }
    const self = this;
    return function bound() {
      return self.run.apply(self, [fn].concat(Array.prototype.slice.call(arguments, 0)));
    };
  }

  intercept(fn) {
    return this.bind(fn);
  }

  add(emitter) {
    if (emitter === null || typeof emitter.on !== "function") {
      throw new TypeError('The "emitter" argument must be an EventEmitter');
    }
    for (let i = 0; i < this.members.length; i++) {
      if (this.members[i].emitter === emitter) {
        return;
      }
    }
    const self = this;
    const handler = function (error) {
      self._routeError(error);
    };
    emitter.on("error", handler);
    this.members.push({ emitter: emitter, handler: handler });
  }

  remove(emitter) {
    for (let i = 0; i < this.members.length; i++) {
      if (this.members[i].emitter !== emitter) {
        continue;
      }
      const member = this.members[i];
      member.emitter.removeListener("error", member.handler);
      this.members.splice(i, 1);
      return;
    }
  }

  dispose() {
    while (this.members.length > 0) {
      const member = this.members.pop();
      member.emitter.removeListener("error", member.handler);
    }
  }
}

function create() {
  return new Domain();
}

const exported = {
  Domain: Domain,
  create: create,
  createDomain: create,
};
Object.defineProperty(exported, "active", {
  enumerable: true,
  get: function active() {
    return stack.length > 0 ? stack[stack.length - 1] : null;
  },
});
Object.defineProperty(exported, "_stack", {
  enumerable: true,
  value: stack,
});

module.exports = exported;
