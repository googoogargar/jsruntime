// JSRuntime JavaScript bootstrap.
//
// Precompiled to QuickJS bytecode at build time (lib/runtime/CMakeLists.txt
// invokes `qjsc -c`) and evaluated by jsrt_context_new(). It must only install
// things that the native core itself needs; Node.js globals (process, console,
// Buffer, ...) are provided by their own subprojects.
"use strict";

(function bootstrap(global) {
  "use strict";

  const defineHidden = (target, name, value) => {
    Object.defineProperty(target, name, {
      value,
      writable: true,
      configurable: true,
      enumerable: false,
    });
  };

  defineHidden(global, "__jsrt_version__", "0.1.0");

  if (typeof global.queueMicrotask !== "function") {
    defineHidden(global, "queueMicrotask", function queueMicrotask(callback) {
      if (typeof callback !== "function") {
        throw new TypeError("The callback argument must be a function");
      }
      Promise.resolve().then(callback);
    });
  }
})(globalThis);
