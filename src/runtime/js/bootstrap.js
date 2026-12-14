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

  if (typeof Error.stackTraceLimit !== "number") {
    Error.stackTraceLimit = 10;
  }

  const originalStackDescriptor =
    Object.getOwnPropertyDescriptor(Error.prototype, "stack");
  if (originalStackDescriptor !== undefined &&
      typeof originalStackDescriptor.get === "function") {
    function makeCallSite(frameText, location) {
      let fileName;
      let lineNumber;
      let columnNumber;
      let nativeFrame = false;
      if (location === "native") {
        nativeFrame = true;
      } else {
        const match = /^(.*):(\d+):(\d+)$/.exec(location);
        if (match !== null) {
          fileName = match[1];
          lineNumber = Number(match[2]);
          columnNumber = Number(match[3]);
        } else {
          fileName = location;
        }
      }
      const callSite = {
        getFileName() {
          return fileName;
        },
        getScriptNameOrSourceURL() {
          return fileName;
        },
        getLineNumber() {
          return lineNumber === undefined ? null : lineNumber;
        },
        getColumnNumber() {
          return columnNumber === undefined ? null : columnNumber;
        },
        getPosition() {
          return [this.getLineNumber(), this.getColumnNumber()];
        },
        getFunctionName() {
          const name = /^([^(]+?)\s*\(/.exec(frameText);
          if (name === null) {
            return null;
          }
          const value = name[1].trim();
          return value === "<anonymous>" ? null : value;
        },
        getMethodName() {
          return this.getFunctionName();
        },
        getTypeName() {
          return null;
        },
        getThis() {
          return undefined;
        },
        getEvalOrigin() {
          return undefined;
        },
        isEval() {
          return false;
        },
        isNative() {
          return nativeFrame;
        },
        isConstructor() {
          return /^new\s/.test(frameText);
        },
        isToplevel() {
          return this.getFunctionName() === null;
        },
        isPromiseAll() {
          return false;
        },
        getPromiseIndex() {
          return null;
        },
        isAsync() {
          return false;
        },
        toString() {
          return frameText;
        },
      };
      return callSite;
    }

    function parseCallSites(raw) {
      const frames = [];
      if (typeof raw !== "string") {
        return frames;
      }
      const lines = raw.split("\n");
      for (let i = 0; i < lines.length; i++) {
        const trimmed = lines[i].trim();
        if (trimmed.indexOf("at ") !== 0) {
          continue;
        }
        const frameText = trimmed.slice(3);
        let functionPart = "";
        let location = frameText;
        const parenIndex = frameText.lastIndexOf(" (");
        if (parenIndex !== -1 && frameText[frameText.length - 1] === ")") {
          functionPart = frameText.slice(0, parenIndex);
          location = frameText.slice(parenIndex + 2, frameText.length - 1);
        } else if (frameText[frameText.length - 1] === ")") {
          const open = frameText.indexOf("(");
          if (open !== -1) {
            functionPart = frameText.slice(0, open).trim();
            location = frameText.slice(open + 1, frameText.length - 1);
          }
        }
        if (functionPart.startsWith("at ")) {
          functionPart = functionPart.slice(3);
        }
        if (functionPart === "") {
          functionPart = "<anonymous>";
        }
        frames.push(makeCallSite(functionPart + " (" + location + ")", location));
      }
      return frames;
    }

    function stackLimit() {
      return typeof Error.stackTraceLimit === "number"
        ? Error.stackTraceLimit
        : 10;
    }

    Object.defineProperty(Error.prototype, "stack", {
      configurable: true,
      enumerable: false,
      get() {
        const raw = originalStackDescriptor.get.call(this);
        const prepare = Error.prepareStackTrace;
        if (typeof prepare === "function") {
          try {
            return prepare(this, parseCallSites(raw).slice(0, stackLimit()));
          } catch (ignored) {
            return raw;
          }
        }
        return raw;
      },
      set(value) {
        originalStackDescriptor.set.call(this, value);
      },
    });

    Error.captureStackTrace = function captureStackTrace(target, constructorOpt) {
      if (target === null || target === undefined ||
          (typeof target !== "object" && typeof target !== "function")) {
        return;
      }
      const holder = new Error();
      const raw = String(originalStackDescriptor.get.call(holder) || "");
      let cached;
      let hasCached = false;
      function captureFrames() {
        let frames = parseCallSites(raw);
        while (frames.length > 0 &&
               /^captureStackTrace\b/.test(frames[0].toString())) {
          frames.shift();
        }
        const constructorName = constructorOpt !== null &&
          constructorOpt !== undefined && typeof constructorOpt.name === "string"
          ? constructorOpt.name
          : "";
        if (constructorName !== "") {
          for (let i = 0; i < frames.length; i++) {
            if (frames[i].getFunctionName() === constructorName) {
              frames = frames.slice(i + 1);
              break;
            }
          }
        }
        return frames.slice(0, stackLimit());
      }
      Object.defineProperty(target, "stack", {
        configurable: true,
        enumerable: false,
        get() {
          if (hasCached) {
            return cached;
          }
          const prepare = Error.prepareStackTrace;
          if (typeof prepare === "function") {
            cached = prepare(target, captureFrames());
          } else {
            const header = raw.split("\n")[0] || "Error";
            const frames = captureFrames();
            cached = frames.length === 0
              ? header
              : header + "\n" + frames.map(function (frame) {
                  return "    at " + frame.toString();
                }).join("\n");
          }
          hasCached = true;
          return cached;
        },
        set(value) {
          cached = value;
          hasCached = true;
        },
      });
    };
  }

  if (typeof global.queueMicrotask !== "function") {
    defineHidden(global, "queueMicrotask", function queueMicrotask(callback) {
      if (typeof callback !== "function") {
        throw new TypeError("The callback argument must be a function");
      }
      Promise.resolve().then(callback);
    });
  }
})(globalThis);
