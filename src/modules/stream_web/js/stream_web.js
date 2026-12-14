// node:stream/web — WHATWG Streams API (core subset).
//
// Implemented: ReadableStream + default reader (read/cancel/async iteration/
// pipeTo/pipeThrough), WritableStream + default writer (write/close/abort,
// backpressure via ready/desiredSize), TransformStream, TextEncoderStream,
// TextDecoderStream and the two queuing strategies. Byte/BYOB streams and tee()
// are not implemented yet.
"use strict";

const { StringDecoder } = require("node:string_decoder");

function noop() {}

/* ------------------------------------------------------------------------- */
/* ReadableStream                                                            */
/* ------------------------------------------------------------------------- */

class ReadableStreamBYOBRequest {
  constructor(controller, view) {
    this._controller = controller;
    this._view = view;
  }

  get view() {
    return this._view;
  }

  respond(bytesWritten) {
    this._controller._respondByob(this, Number(bytesWritten) | 0);
  }
}

class ReadableStreamDefaultController {
  constructor(stream) {
    this._stream = stream;
    this._bytes = stream._source.type === "bytes";
    this._byobRequest = null;
    this._pendingByob = null;
  }

  get byobRequest() {
    return this._byobRequest;
  }

  _readInto(view) {
    const stream = this._stream;
    if (stream._state === "errored") {
      return Promise.reject(stream._storedError);
    }
    if (stream._queue.length > 0) {
      const chunk = stream._queue.shift();
      stream._queueSize--;
      const bytes = chunk instanceof Uint8Array ? chunk : Buffer.from(chunk);
      const count = Math.min(bytes.length, view.byteLength);
      view.set(bytes.subarray(0, count));
      if (count < bytes.length) {
        stream._queue.unshift(bytes.subarray(count));
      }
      stream._callPullIfNeeded();
      return Promise.resolve({
        value: new Uint8Array(view.buffer, view.byteOffset, count),
        done: false,
      });
    }
    if (stream._state === "closed") {
      return Promise.resolve({
        value: new Uint8Array(view.buffer, view.byteOffset, 0),
        done: true,
      });
    }
    const controller = this;
    const promise = new Promise(function (resolve, reject) {
      controller._pendingByob = { view: view, resolve: resolve, reject: reject };
      controller._byobRequest = new ReadableStreamBYOBRequest(controller, view);
    });
    stream._callPullIfNeeded();
    return promise;
  }

  _respondByob(request, bytesWritten) {
    if (this._pendingByob === null || this._byobRequest !== request) {
      throw new TypeError("The BYOB request is no longer active");
    }
    const pending = this._pendingByob;
    const view = pending.view;
    const count = Math.min(Math.max(bytesWritten, 0), view.byteLength);
    this._pendingByob = null;
    this._byobRequest = null;
    pending.resolve({
      value: new Uint8Array(view.buffer, view.byteOffset, count),
      done: false,
    });
  }

  get desiredSize() {
    return this._stream._hwm - this._stream._queueSize;
  }

  enqueue(chunk) {
    const stream = this._stream;
    if (stream._state === "closed") {
      throw new TypeError("Cannot enqueue a chunk into a closed stream");
    }
    if (stream._state === "errored") {
      throw stream._storedError;
    }
    if (stream._closeRequested) {
      throw new TypeError("Cannot enqueue after close() was called");
    }
    stream._queue.push(chunk);
    stream._queueSize++;
    stream._fulfillReadRequests();
    stream._callPullIfNeeded();
  }

  close() {
    const stream = this._stream;
    if (stream._state !== "readable" || stream._closeRequested) {
      return;
    }
    stream._closeRequested = true;
    stream._fulfillReadRequests();
    stream._maybeClose();
  }

  error(error) {
    this._stream._error(error);
  }
}

class ReadableStreamDefaultReader {
  constructor(stream) {
    this._stream = stream;
    this._released = false;
  }

  get closed() {
    return this._stream._closedPromise;
  }

  read() {
    const stream = this._stream;
    if (this._released) {
      return Promise.reject(new TypeError("This reader has been released"));
    }
    if (stream._state === "errored") {
      return Promise.reject(stream._storedError);
    }
    if (stream._queue.length > 0) {
      const value = stream._queue.shift();
      stream._queueSize--;
      stream._callPullIfNeeded();
      stream._maybeClose();
      return Promise.resolve({ value: value, done: false });
    }
    if (stream._state === "closed") {
      return Promise.resolve({ value: undefined, done: true });
    }
    const request = {};
    const promise = new Promise(function (resolve, reject) {
      request.resolve = resolve;
      request.reject = reject;
    });
    stream._readRequests.push(request);
    stream._callPullIfNeeded();
    return promise;
  }

  releaseLock() {
    if (this._released) {
      return;
    }
    this._released = true;
    this._stream._reader = null;
    const stream = this._stream;
    while (stream._readRequests.length > 0) {
      stream._readRequests.shift().reject(
        new TypeError("The reader was released before the request completed")
      );
    }
  }

  cancel(reason) {
    return this._stream.cancel(reason);
  }
}

class ReadableStreamBYOBReader {
  constructor(stream) {
    this._stream = stream;
    this._reader = new ReadableStreamDefaultReader(stream);
    this._leftover = null;
    this._released = false;
    stream._reader = this;
  }

  get closed() {
    return this._reader.closed;
  }

  async read(view) {
    if (this._released) {
      throw new TypeError("This reader has been released");
    }
    if (!(view instanceof Uint8Array) || view.byteLength === 0) {
      throw new TypeError("BYOB reads require a non-empty Uint8Array");
    }
    const byteController = this._stream._controller;
    if (byteController !== null && byteController._bytes === true &&
        (this._leftover === null || this._leftover.length === 0)) {
      return byteController._readInto(view);
    }
    let bytes;
    if (this._leftover !== null && this._leftover.length > 0) {
      bytes = this._leftover;
    } else {
      const result = await this._reader.read();
      if (result.done) {
        return {
          value: new Uint8Array(view.buffer, view.byteOffset, 0),
          done: true,
        };
      }
      const chunk = result.value;
      if (chunk instanceof Uint8Array) {
        bytes = chunk;
      } else if (typeof chunk === "string") {
        bytes = Buffer.from(chunk, "utf8");
      } else {
        bytes = Buffer.from(chunk);
      }
    }
    const count = Math.min(bytes.length, view.byteLength);
    view.set(bytes.subarray(0, count));
    this._leftover = count < bytes.length ? bytes.subarray(count) : null;
    return {
      value: new Uint8Array(view.buffer, view.byteOffset, count),
      done: false,
    };
  }

  releaseLock() {
    if (this._released) {
      return;
    }
    this._released = true;
    this._reader.releaseLock();
  }

  cancel(reason) {
    return this._stream.cancel(reason);
  }
}

class ReadableStream {
  constructor(source, strategy) {
    source = source || {};
    strategy = strategy || {};
    this._source = source;
    this._hwm =
      typeof strategy.highWaterMark === "number" ? strategy.highWaterMark : 1;
    this._queue = [];
    this._queueSize = 0;
    this._readRequests = [];
    this._state = "readable";
    this._storedError = undefined;
    this._closeRequested = false;
    this._reader = null;
    this._pulling = false;
    this._pullAgain = false;
    this._closedPromise = new Promise((resolve, reject) => {
      this._resolveClosed = resolve;
      this._rejectClosed = reject;
    });
    this._closedPromise.catch(noop);
    this._controller = new ReadableStreamDefaultController(this);
    if (typeof this._source.start === "function") {
      try {
        this._source.start(this._controller);
      } catch (error) {
        this._error(error);
      }
    }
    this._callPullIfNeeded();
  }

  get locked() {
    return this._reader !== null;
  }

  getReader(options) {
    if (this._reader !== null) {
      throw new TypeError("ReadableStream is already locked");
    }
    if (options !== null && typeof options === "object" && options.mode === "byob") {
      return new ReadableStreamBYOBReader(this);
    }
    this._reader = new ReadableStreamDefaultReader(this);
    return this._reader;
  }

  cancel(reason) {
    if (this._reader !== null) {
      return Promise.reject(new TypeError("Cannot cancel a locked stream"));
    }
    if (this._state === "errored") {
      return Promise.reject(this._storedError);
    }
    this._closeRequested = true;
    this._state = "closed";
    this._queue = [];
    this._queueSize = 0;
    this._resolveClosed();
    this._fulfillReadRequests();
    if (typeof this._source.cancel === "function") {
      return Promise.resolve(this._source.cancel(reason)).then(noop);
    }
    return Promise.resolve();
  }

  async pipeTo(destination) {
    const reader = this.getReader();
    const writer = destination.getWriter();
    try {
      for (;;) {
        const result = await reader.read();
        if (result.done) {
          break;
        }
        await writer.write(result.value);
      }
      await writer.close();
    } catch (error) {
      try {
        await writer.abort(error);
      } catch (ignored) {
        /* abort failures do not mask the original error */
      }
      throw error;
    } finally {
      reader.releaseLock();
    }
  }

  pipeThrough(transform, options) {
    this.pipeTo(transform.writable, options).catch((error) => {
      transform.readable.cancel(error).catch(noop);
    });
    return transform.readable;
  }

  _fulfillReadRequests() {
    while (this._readRequests.length > 0) {
      if (this._queue.length > 0) {
        const request = this._readRequests.shift();
        const value = this._queue.shift();
        this._queueSize--;
        request.resolve({ value: value, done: false });
      } else if (this._closeRequested || this._state === "closed") {
        this._readRequests.shift().resolve({ value: undefined, done: true });
      } else {
        break;
      }
    }
    this._maybeClose();
  }

  _maybeClose() {
    if (
      this._closeRequested &&
      this._queue.length === 0 &&
      this._state === "readable"
    ) {
      this._state = "closed";
      this._resolveClosed();
      while (this._readRequests.length > 0) {
        this._readRequests.shift().resolve({ value: undefined, done: true });
      }
    }
  }

  _error(error) {
    if (this._state === "errored" || this._state === "closed") {
      return;
    }
    this._state = "errored";
    this._storedError = error;
    this._queue = [];
    this._queueSize = 0;
    this._rejectClosed(error);
    while (this._readRequests.length > 0) {
      this._readRequests.shift().reject(error);
    }
  }

  _needsPull() {
    if (this._state !== "readable" || this._closeRequested) {
      return false;
    }
    if (this._readRequests.length > 0) {
      return true;
    }
    return this._queueSize < this._hwm;
  }

  _callPullIfNeeded() {
    if (this._pulling) {
      if (this._needsPull()) {
        this._pullAgain = true;
      }
      return;
    }
    if (typeof this._source.pull !== "function" || !this._needsPull()) {
      return;
    }
    this._pulling = true;
    const self = this;
    Promise.resolve(this._source.pull(this._controller)).then(
      function () {
        self._pulling = false;
        if (self._pullAgain) {
          self._pullAgain = false;
          self._callPullIfNeeded();
        }
      },
      function (error) {
        self._pulling = false;
        self._error(error);
      }
    );
  }

  tee() {
    const reader = this.getReader();
    const states = [];
    let pumping = false;
    let finished = false;
    const pump = async () => {
      if (pumping || finished) {
        return;
      }
      pumping = true;
      try {
        while (!finished) {
          const result = await reader.read();
          if (result.done) {
            finished = true;
            for (const state of states) {
              if (!state.canceled && state.controller !== null) {
                try {
                  state.controller.close();
                } catch (ignored) {
                  /* already closed */
                }
              }
            }
            return;
          }
          for (const state of states) {
            if (!state.canceled && state.controller !== null) {
              try {
                state.controller.enqueue(result.value);
              } catch (ignored) {
                /* branch closed */
              }
            }
          }
        }
      } catch (error) {
        finished = true;
        for (const state of states) {
          if (!state.canceled && state.controller !== null) {
            try {
              state.controller.error(error);
            } catch (ignored) {
              /* already errored */
            }
          }
        }
      } finally {
        pumping = false;
      }
    };
    for (let i = 0; i < 2; i++) {
      const state = { controller: null, canceled: false, stream: null };
      state.stream = new ReadableStream({
        start(controller) {
          state.controller = controller;
        },
        pull() {
          return pump();
        },
        cancel(reason) {
          state.canceled = true;
          if (states.every((entry) => entry.canceled)) {
            finished = true;
            return reader.cancel(reason);
          }
          return undefined;
        },
      });
      states.push(state);
    }
    return [states[0].stream, states[1].stream];
  }

  static from(iterable) {
    return new ReadableStream({
      async start(controller) {
        try {
          for await (const chunk of iterable) {
            controller.enqueue(chunk);
          }
          controller.close();
        } catch (error) {
          controller.error(error);
        }
      },
    });
  }

  [Symbol.asyncIterator]() {
    const reader = this.getReader();
    const self = this;
    return {
      next: function () {
        return reader.read();
      },
      return: function (value) {
        reader.releaseLock();
        return Promise.resolve({ value: value, done: true });
      },
      [Symbol.asyncIterator]: function () {
        return this;
      },
    };
  }
}

/* ------------------------------------------------------------------------- */
/* WritableStream                                                            */
/* ------------------------------------------------------------------------- */

class WritableStreamDefaultWriter {
  constructor(stream) {
    this._stream = stream;
    this._released = false;
  }

  get closed() {
    return this._stream._closedPromise;
  }

  get ready() {
    const stream = this._stream;
    if (stream._state !== "writable") {
      return Promise.reject(
        stream._storedError || new TypeError("The stream is not writable")
      );
    }
    if (stream._queueSize < stream._hwm) {
      return Promise.resolve();
    }
    const request = {};
    const promise = new Promise(function (resolve, reject) {
      request.resolve = resolve;
      request.reject = reject;
    });
    stream._readyWaiters.push(request);
    return promise;
  }

  get desiredSize() {
    return this._stream._hwm - this._stream._queueSize;
  }

  write(chunk) {
    if (this._released) {
      return Promise.reject(new TypeError("This writer has been released"));
    }
    return this._stream._enqueueWrite(chunk);
  }

  close() {
    return this._stream._closeWriter();
  }

  abort(reason) {
    return this._stream.abort(reason);
  }

  releaseLock() {
    if (this._released) {
      return;
    }
    this._released = true;
    this._stream._writer = null;
  }
}

class WritableStream {
  constructor(sink, strategy) {
    sink = sink || {};
    strategy = strategy || {};
    this._sink = sink;
    this._hwm =
      typeof strategy.highWaterMark === "number" ? strategy.highWaterMark : 1;
    this._queue = [];
    this._queueSize = 0;
    this._writing = false;
    this._state = "writable";
    this._storedError = undefined;
    this._closeRequested = false;
    this._closing = false;
    this._writer = null;
    this._readyWaiters = [];
    this._closedPromise = new Promise((resolve, reject) => {
      this._resolveClosed = resolve;
      this._rejectClosed = reject;
    });
    this._closedPromise.catch(noop);
    if (typeof this._sink.start === "function") {
      try {
        const result = this._sink.start();
        if (result && typeof result.then === "function") {
          result.catch((error) => this._error(error));
        }
      } catch (error) {
        this._error(error);
      }
    }
  }

  get locked() {
    return this._writer !== null;
  }

  close() {
    if (this.locked) {
      return Promise.reject(new TypeError("WritableStream is locked"));
    }
    const writer = this.getWriter();
    return writer.close();
  }

  get locked() {
    return this._writer !== null;
  }

  getWriter() {
    if (this._writer !== null) {
      throw new TypeError("WritableStream is already locked");
    }
    this._writer = new WritableStreamDefaultWriter(this);
    return this._writer;
  }

  abort(reason) {
    if (this._state === "closed") {
      return Promise.resolve();
    }
    if (this._state === "errored") {
      return Promise.reject(this._storedError);
    }
    const self = this;
    const aborted =
      typeof this._sink.abort === "function"
        ? Promise.resolve(this._sink.abort(reason)).then(noop, noop)
        : Promise.resolve();
    this._error(reason);
    return aborted.catch(noop).then(function () {
      return undefined;
    });
  }

  _enqueueWrite(chunk) {
    if (this._state !== "writable") {
      return Promise.reject(
        this._storedError || new TypeError("The stream is not writable")
      );
    }
    const self = this;
    return new Promise(function (resolve, reject) {
      self._queue.push({ chunk: chunk, resolve: resolve, reject: reject });
      self._queueSize++;
      self._processQueue();
    });
  }

  _closeWriter() {
    if (this._state === "errored") {
      return Promise.reject(this._storedError);
    }
    if (this._state === "closed") {
      return Promise.resolve();
    }
    this._closeRequested = true;
    this._processQueue();
    return this._closedPromise;
  }

  _processQueue() {
    if (this._writing || this._state !== "writable") {
      return;
    }
    if (this._queue.length === 0) {
      if (this._closeRequested && !this._closing) {
        this._closing = true;
        const self = this;
        const closing =
          typeof this._sink.close === "function"
            ? Promise.resolve(this._sink.close())
            : Promise.resolve();
        closing.then(
          function () {
            self._state = "closed";
            self._resolveClosed();
            self._notifyReady();
          },
          function (error) {
            self._error(error);
          }
        );
      }
      return;
    }
    const item = this._queue.shift();
    this._writing = true;
    const self = this;
    const written =
      typeof this._sink.write === "function"
        ? Promise.resolve(this._sink.write(item.chunk))
        : Promise.resolve();
    written.then(
      function () {
        self._writing = false;
        self._queueSize--;
        item.resolve();
        self._notifyReady();
        self._processQueue();
      },
      function (error) {
        self._writing = false;
        self._queueSize--;
        item.reject(error);
        self._error(error);
      }
    );
  }

  _notifyReady() {
    if (this._state !== "writable") {
      return;
    }
    if (this._queueSize < this._hwm) {
      while (this._readyWaiters.length > 0) {
        this._readyWaiters.shift().resolve();
      }
    }
  }

  _error(error) {
    if (this._state === "errored" || this._state === "closed") {
      return;
    }
    this._state = "errored";
    this._storedError = error;
    while (this._queue.length > 0) {
      this._queue.shift().reject(error);
    }
    this._queueSize = 0;
    this._rejectClosed(error);
    while (this._readyWaiters.length > 0) {
      this._readyWaiters.shift().reject(error);
    }
  }
}

/* ------------------------------------------------------------------------- */
/* TransformStream and text streams                                          */
/* ------------------------------------------------------------------------- */

class TransformStream {
  constructor(transformer, writableStrategy, readableStrategy) {
    transformer = transformer || {};
    let controller = null;
    this.readable = new ReadableStream(
      {
        start: function (readableController) {
          controller = readableController;
          if (typeof transformer.start === "function") {
            return transformer.start(readableController);
          }
        },
        cancel: function (reason) {
          if (typeof transformer.cancel === "function") {
            return transformer.cancel(reason);
          }
        },
      },
      readableStrategy
    );
    this.writable = new WritableStream(
      {
        write: function (chunk) {
          if (typeof transformer.transform === "function") {
            return Promise.resolve(transformer.transform(chunk, controller));
          }
          controller.enqueue(chunk);
        },
        close: function () {
          if (typeof transformer.flush === "function") {
            return Promise.resolve(transformer.flush(controller)).then(function () {
              controller.close();
            });
          }
          controller.close();
        },
        abort: function (reason) {
          controller.error(reason);
          if (typeof transformer.cancel === "function") {
            return transformer.cancel(reason);
          }
        },
      },
      writableStrategy
    );
  }
}

class TextEncoderStream {
  constructor() {
    this._transform = new TransformStream({
      transform: function (chunk, controller) {
        controller.enqueue(Buffer.from(String(chunk), "utf8"));
      },
    });
    this.readable = this._transform.readable;
    this.writable = this._transform.writable;
  }

  get encoding() {
    return "utf-8";
  }
}

class TextDecoderStream {
  constructor(encoding, options) {
    const name = encoding !== null && typeof encoding === "object"
      ? encoding.encoding
      : encoding;
    const label = name === undefined || name === null ? "utf8" : String(name);
    this._encoding = label.toLowerCase().replace(/^utf-?8$/, "utf-8");
    this.fatal = options !== null && typeof options === "object" &&
      options.fatal === true;
    this.ignoreBOM = options !== null && typeof options === "object" &&
      options.ignoreBOM === true;
    const decoder = new StringDecoder(label);
    this._transform = new TransformStream({
      transform: function (chunk, controller) {
        const text = decoder.write(Buffer.from(chunk));
        if (text !== "") {
          controller.enqueue(text);
        }
      },
      flush: function (controller) {
        const text = decoder.end();
        if (text !== "") {
          controller.enqueue(text);
        }
      },
    });
    this.readable = this._transform.readable;
    this.writable = this._transform.writable;
  }

  get encoding() {
    return this._encoding;
  }
}

/* ------------------------------------------------------------------------- */
/* Queuing strategies                                                        */
/* ------------------------------------------------------------------------- */

class CountQueuingStrategy {
  constructor(init) {
    this.highWaterMark = init && init.highWaterMark !== undefined ? init.highWaterMark : 0;
  }
  size() {
    return 1;
  }
}

class ByteLengthQueuingStrategy {
  constructor(init) {
    this.highWaterMark = init && init.highWaterMark !== undefined ? init.highWaterMark : 0;
  }
  size(chunk) {
    return chunk.byteLength !== undefined ? chunk.byteLength : chunk.length;
  }
}

function exposeGlobal(name, value) {
  Object.defineProperty(globalThis, name, {
    value: value,
    writable: true,
    configurable: true,
    enumerable: false,
  });
}


class CompressionStream {
  constructor(format, options) {
    const factories = {
      gzip: "createGzip",
      deflate: "createDeflate",
      "deflate-raw": "createDeflateRaw",
    };
    const name = factories[String(format)];
    if (name === undefined) {
      throw new TypeError("Unsupported compression format: " + format);
    }
    const zlib = require("node:zlib");
    const stream = require("node:stream");
    const transform = zlib[name](options || {});
    this.readable = stream.Readable.toWeb(transform);
    this.writable = stream.Writable.toWeb(transform);
  }
}

class DecompressionStream {
  constructor(format, options) {
    const factories = {
      gzip: "createGunzip",
      deflate: "createInflate",
      "deflate-raw": "createInflateRaw",
    };
    const name = factories[String(format)];
    if (name === undefined) {
      throw new TypeError("Unsupported decompression format: " + format);
    }
    const zlib = require("node:zlib");
    const stream = require("node:stream");
    const transform = zlib[name](options || {});
    this.readable = stream.Readable.toWeb(transform);
    this.writable = stream.Writable.toWeb(transform);
  }
}

const exported = {
  ReadableStream: ReadableStream,
  ReadableStreamDefaultController: ReadableStreamDefaultController,
  ReadableStreamDefaultReader: ReadableStreamDefaultReader,
  WritableStream: WritableStream,
  WritableStreamDefaultWriter: WritableStreamDefaultWriter,
  TransformStream: TransformStream,
  TextEncoderStream: TextEncoderStream,
  TextDecoderStream: TextDecoderStream,
  CountQueuingStrategy: CountQueuingStrategy,
  CompressionStream: CompressionStream,
  DecompressionStream: DecompressionStream,
  ByteLengthQueuingStrategy: ByteLengthQueuingStrategy,
};

/* Overwrite the loader's lazy accessors without reading them (reading would
 * re-enter the module loader before its exports are registered). */
for (const name of Object.keys(exported)) {
  exposeGlobal(name, exported[name]);
}

exported.ReadableStreamBYOBReader = ReadableStreamBYOBReader;
exported.ReadableStreamBYOBRequest = ReadableStreamBYOBRequest;

module.exports = exported;
