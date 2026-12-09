// node:inspector — degraded stub (no debugger on mobile).
"use strict";

const { EventEmitter } = require("node:events");
const process = require("node:process");

let sessionUrl = null;

function open(port, host, wait) {
  sessionUrl = "ws://127.0.0.1:" + (port === undefined ? 9229 : port) + "/";
  return sessionUrl;
}

function close() {
  sessionUrl = null;
}

function url() {
  return sessionUrl;
}

function waitForDebugger() {}

class Session extends EventEmitter {
  connect(callback) {
    if (typeof callback === "function") {
      process.nextTick(callback);
    }
  }

  connectToMainThread(callback) {
    this.connect(callback);
  }

  disconnect(callback) {
    this.emit("disconnect");
    if (typeof callback === "function") {
      process.nextTick(callback);
    }
  }

  post(method, params, callback) {
    if (typeof params === "function") {
      callback = params;
    }
    if (typeof callback === "function") {
      process.nextTick(function () {
        callback(null, {});
      });
    }
  }
}

module.exports = {
  open: open,
  close: close,
  url: url,
  waitForDebugger: waitForDebugger,
  Session: Session,
};
