// node:async_context — async context (AsyncLocalStorage/AsyncResource).
"use strict";

const asyncHooks = require("node:async_hooks");

module.exports = {
  AsyncLocalStorage: asyncHooks.AsyncLocalStorage,
  AsyncResource: asyncHooks.AsyncResource,
};
