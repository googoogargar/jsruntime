// node:diagnostic_channel — degraded, pure-JS diagnostic channels.
"use strict";

const channels = new Map();

class Channel {
  constructor(name) {
    this.name = name;
    this._subscribers = [];
  }

  get hasSubscribers() {
    return this._subscribers.length > 0;
  }

  subscribe(handler) {
    if (typeof handler !== "function") {
      throw new TypeError('The "handler" argument must be a function');
    }
    this._subscribers.push(handler);
    const self = this;
    return {
      channel: this,
      dispose: function () {
        self.unsubscribe(handler);
      },
    };
  }

  unsubscribe(handler) {
    const index = this._subscribers.indexOf(handler);
    if (index !== -1) {
      this._subscribers.splice(index, 1);
    }
  }

  publish(message) {
    for (let i = 0; i < this._subscribers.length; i++) {
      this._subscribers[i](message);
    }
  }
}

function channel(name) {
  let existing = channels.get(name);
  if (existing === undefined) {
    existing = new Channel(name);
    channels.set(name, existing);
  }
  return existing;
}

function tracingChannel(name) {
  return {
    start: channel(name + ":start"),
    end: channel(name + ":end"),
    asyncStart: channel(name + ":asyncStart"),
    asyncEnd: channel(name + ":asyncEnd"),
    error: channel(name + ":error"),
    traceSync(fn, context, thisArg) {
      return fn.call(thisArg, context);
    },
    tracePromise(fn, context, thisArg) {
      return fn.call(thisArg, context);
    },
    traceCallback(fn, context, thisArg) {
      return fn.call(thisArg, context);
    },
  };
}

module.exports = {
  subscribe: function (name, handler) { return channel(name).subscribe(handler); },
  unsubscribe: function (name, handler) { channel(name).unsubscribe(handler); },
  hasSubscribers: function (name) { return channel(name).hasSubscribers; },
  channel: channel,
  tracingChannel: tracingChannel,
  Channel: Channel,
};
