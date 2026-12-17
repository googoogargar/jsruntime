// node:stream — Node.js-style streams (core subset).
//
// Implemented: Stream base, Readable (flowing/paused, push/read, encoding,
// async iterator, pipe), Writable (backpressure, cork/uncork, final, drain),
// Duplex, Transform, PassThrough, pipeline() and finished().
"use strict";

const EventEmitter = require("node:events");
const process = require("node:process");

let kDefaultHighWaterMark = 16384;
let kDefaultObjectModeHighWaterMark = 16;

function getDefaultHighWaterMark(objectMode) {
  return objectMode === true ? kDefaultObjectModeHighWaterMark
                             : kDefaultHighWaterMark;
}

function setDefaultHighWaterMark(objectMode, value) {
  const size = Number(value);
  if (!Number.isInteger(size) || size < 0) {
    const error = new RangeError('The "value" argument is out of range');
    error.code = "ERR_OUT_OF_RANGE";
    throw error;
  }
  if (objectMode === true) {
    kDefaultObjectModeHighWaterMark = size;
  } else {
    kDefaultHighWaterMark = size;
  }
}

function addAbortSignal(signal, stream) {
  if (signal === null || signal === undefined ||
      typeof signal.addEventListener !== "function") {
    const error = new TypeError('The "signal" argument must be an AbortSignal');
    error.code = "ERR_INVALID_ARG_TYPE";
    throw error;
  }
  function onAbort() {
    const error = new Error("The operation was aborted");
    error.name = "AbortError";
    error.code = "ABORT_ERR";
    stream.destroy(error);
  }
  if (signal.aborted) {
    process.nextTick(onAbort);
    return stream;
  }
  signal.addEventListener("abort", onAbort, { once: true });
  const cleanup = function () {
    signal.removeEventListener("abort", onAbort);
  };
  stream.once("close", cleanup);
  stream.once("end", cleanup);
  return stream;
}

function nextTick(fn) {
  process.nextTick(fn);
}

function isReadable(stream) {
  return stream !== null && typeof stream === "object" && typeof stream.read === "function";
}

function isWritable(stream) {
  return stream !== null && typeof stream === "object" && typeof stream.write === "function";
}

function makeError(code, message, ErrorType) {
  const error = new (ErrorType || Error)(message);
  error.code = code;
  return error;
}

function bufferSize(chunk, state) {
  if (state.objectMode) {
    return 1;
  }
  return typeof chunk === "string" ? Buffer.byteLength(chunk) : chunk.length;
}

class Stream extends EventEmitter {
  destroy(error) {
    if (this._destroyed === true) {
      return this;
    }
    this._destroyed = true;
    if (error !== undefined && error !== null && this.listenerCount("error") > 0) {
      this.emit("error", error);
    }
    this.emit("close");
    return this;
  }

  get destroyed() {
    return this._destroyed === true;
  }

  [Symbol.dispose]() {
    if (typeof this.destroy === "function") {
      this.destroy();
    }
  }

  pipe(destination, options) {
    const source = this;
    const onData = function (chunk) {
      if (destination.writableNeedDrain === true) {
        source.pause();
      }
      if (destination.write(chunk) === false) {
        source.pause();
      }
    };
    const onDrain = function () {
      source.resume();
    };
    const onEnd = function () {
      destination.end();
    };
    const onClose = function () {
      destination.destroy();
    };
    source.on("data", onData);
    destination.on("drain", onDrain);
    source.once("end", onEnd);
    source.once("close", onClose);
    destination.emit("pipe", source);
    return destination;
  }
}

/* ------------------------------------------------------------------------- */
/* Readable                                                                   */
/* ------------------------------------------------------------------------- */

class Readable extends Stream {
  constructor(options) {
    super();
    options = options || {};
    this._readableState = {
      objectMode: options.objectMode === true,
      highWaterMark:
        options.highWaterMark !== undefined
          ? options.highWaterMark
          : options.objectMode === true
          ? kDefaultObjectModeHighWaterMark
          : kDefaultHighWaterMark,
      buffer: [],
      length: 0,
      flowing: null,
      reading: false,
      didRead: false,
      ended: false,
      endEmitted: false,
      needReadable: false,
      decoder: null,
      pipes: [],
      destroyed: false,
    };
    this.readable = true;
    if (typeof options.read === "function") {
      this._read = options.read;
    }
    if (options.encoding !== undefined) {
      this.setEncoding(options.encoding);
    }
  }

  get readableLength() {
    return this._readableState.length;
  }
  get readableHighWaterMark() {
    return this._readableState.highWaterMark;
  }
  get readableFlowing() {
    return this._readableState.flowing;
  }
  get readableEnded() {
    return this._readableState.endEmitted;
  }
  get readableDidRead() {
    return this._readableState.didRead;
  }
  get readableObjectMode() {
    return this._readableState.objectMode;
  }
  get readableEncoding() {
    return this._readableState.encoding || null;
  }
  get readableAborted() {
    return this.destroyed && !this.readableEnded;
  }
  get destroyed() {
    return this._readableState.destroyed;
  }

  _read(size) {
    /* subclasses push data from here */
  }

  setEncoding(encoding) {
    const { StringDecoder } = require("node:string_decoder");
    this._readableState.decoder = new StringDecoder(encoding);
    this._readableState.encoding = encoding;
    return this;
  }

  push(chunk, encoding) {
    const state = this._readableState;
    if (state.destroyed) {
      return false;
    }
    if (chunk === null) {
      state.ended = true;
      if (state.length === 0 && !state.endEmitted) {
        scheduleEnd(this);
      }
      return false;
    }
    if (state.decoder !== null) {
      const bytes =
        typeof chunk === "string"
          ? Buffer.from(chunk, encoding || "utf8")
          : Buffer.from(chunk);
      chunk = state.decoder.write(bytes);
      if (chunk === "") {
        return state.length < state.highWaterMark;
      }
    } else if (typeof chunk === "string") {
      chunk = state.objectMode ? chunk : Buffer.from(chunk, encoding || "utf8");
    } else if (!state.objectMode && chunk instanceof Uint8Array &&
               !Buffer.isBuffer(chunk)) {
      chunk = Buffer.from(chunk);
    } else if (!state.objectMode && !(chunk instanceof Uint8Array)) {
      chunk = Buffer.from(chunk);
    }

    state.buffer.push(chunk);
    state.length += bufferSize(chunk, state);

    if (state.flowing === true) {
      scheduleFlow(this);
    } else if (state.needReadable) {
      state.needReadable = false;
      this.emit("readable");
    }
    return state.length < state.highWaterMark;
  }

  unshift(chunk, encoding) {
    if (chunk === null) {
      return;
    }
    if (typeof chunk === "string") {
      chunk = this._readableState.objectMode ? chunk : Buffer.from(chunk, encoding || "utf8");
    }
    this._readableState.buffer.unshift(chunk);
    this._readableState.length += bufferSize(chunk, this._readableState);
    if (this._readableState.needReadable) {
      this._readableState.needReadable = false;
      this.emit("readable");
    }
  }

  /* Consume exactly n bytes, combining buffered chunks as needed. */
  _consumeBytes(n) {
    const state = this._readableState;
    if (state.length === 0) {
      return null;
    }
    if (state.objectMode) {
      const value = state.buffer.shift();
      state.length -= 1;
      return value;
    }
    const total = Math.min(n, state.length);
    if (total <= 0) {
      return null;
    }
    let result;
    if (state.buffer.length === 1 && total === state.buffer[0].length && total === state.length) {
      result = state.buffer.shift();
    } else {
      const chunks = [];
      let collected = 0;
      while (collected < total) {
        const head = state.buffer[0];
        const need = total - collected;
        if (head.length <= need) {
          chunks.push(head);
          state.buffer.shift();
          collected += head.length;
        } else {
          chunks.push(head.subarray(0, need));
          state.buffer[0] = head.subarray(need);
          collected += need;
        }
      }
      result = Buffer.concat(chunks.map((chunk) => Buffer.from(chunk)));
    }
    state.length -= total;
    return result;
  }

  async toArray() {
    const chunks = [];
    for await (const chunk of this) {
      chunks.push(chunk);
    }
    return chunks;
  }

  read(n) {
    const state = this._readableState;
    if (state.destroyed) {
      return null;
    }
    const pull = () => {
      state.needReadable = true;
      if (!state.reading) {
        state.reading = true;
        this._read(state.highWaterMark);
        state.reading = false;
      }
    };
    if (state.buffer.length === 0) {
      if (state.ended) {
        scheduleEnd(this);
        return null;
      }
      pull();
      /* A synchronous _read() may have pushed data immediately. Node returns
       * that chunk from this read() rather than forcing another tick. */
      if (state.buffer.length !== 0) {
        return this._consumeBytes(n === undefined || n === 0
          ? state.length : n);
      }
      return null;
    }
    let chunk;
    if (n === undefined || state.objectMode) {
      /* Node.js returns one buffered chunk at a time when no size is given. */
      chunk = consumeOneChunk(this);
    } else if (n > state.length) {
      if (!state.ended) {
        pull();
        return null;
      }
      chunk = this._consumeBytes(state.length);
    } else {
      chunk = this._consumeBytes(n);
    }
    if (state.length === 0 && state.ended) {
      scheduleEnd(this);
    }
    if (this.listenerCount("data") > 0 && state.flowing === true) {
      scheduleFlow(this);
    }
    if (chunk !== null) {
      state.didRead = true;
    }
    return chunk;
  }

  resume() {
    const state = this._readableState;
    if (state.flowing === true) {
      return this;
    }
    state.flowing = true;
    this.emit("resume");
    scheduleFlow(this);
    return this;
  }

  pause() {
    if (this._readableState.flowing !== false) {
      this._readableState.flowing = false;
      this.emit("pause");
    }
    return this;
  }

  isPaused() {
    return this._readableState.flowing === false;
  }

  on(event, listener) {
    super.on(event, listener);
    if (event === "data") {
      this.resume();
    }
    return this;
  }

  addListener(event, listener) {
    return this.on(event, listener);
  }

  once(event, listener) {
    super.once(event, listener);
    if (event === "data") {
      this.resume();
    }
    return this;
  }

  pipe(destination, options) {
    const state = this._readableState;
    const self = this;
    state.pipes.push(destination);
    /* Register the drain handler before the first write: middlewares such as
     * compression can emit 'drain' synchronously inside write(). */
    const onDrain = function () {
      self.resume();
    };
    destination.on("drain", onDrain);
    this.on("data", function (chunk) {
      if (destination.write(chunk) === false) {
        self.pause();
      }
    });
    this.once("end", function () {
      destination.removeListener("drain", onDrain);
      destination.end();
    });
    destination.emit("pipe", this);
    this.resume();
    return destination;
  }

  unpipe(destination) {
    const pipes = this._readableState.pipes;
    if (destination === undefined) {
      pipes.length = 0;
    } else {
      const index = pipes.indexOf(destination);
      if (index !== -1) {
        pipes.splice(index, 1);
      }
    }
    return this;
  }

  destroy(error) {
    const state = this._readableState;
    if (state.destroyed) {
      return this;
    }
    state.destroyed = true;
    state.flowing = false;
    const self = this;
    nextTick(function () {
      if (error) {
        self.emit("error", error);
      }
      self.emit("close");
    });
    return this;
  }

  iterator(options) {
    const self = this;
    const destroyOnReturn = options !== undefined && options !== null &&
      options.destroyOnReturn === true;
    const base = this[Symbol.asyncIterator]();
    return {
      next: function () { return base.next(); },
      return: function (value) {
        if (destroyOnReturn) {
          self.destroy();
        }
        return base.return !== undefined
          ? base.return(value) : Promise.resolve({ done: true, value: value });
      },
      throw: function (error) {
        return base.throw !== undefined
          ? base.throw(error) : Promise.reject(error);
      },
      [Symbol.asyncIterator]: function () { return this; },
    };
  }

  async *[Symbol.asyncIterator]() {
    for (;;) {
      const chunk =
        this._readableState.buffer.length > 0 ? consumeOneChunk(this) : this.read();
      if (chunk !== null) {
        yield chunk;
        continue;
      }
      /* A synchronous _read() may have buffered data after read() returned. */
      if (this._readableState.length > 0) {
        continue;
      }
      if (this._readableState.ended) {
        return;
      }
      await new Promise((resolve, reject) => {
        const cleanup = (self) => {
          self.removeListener("readable", onReadable);
          self.removeListener("end", onEnd);
          self.removeListener("error", onError);
        };
        const self = this;
        function onReadable() {
          cleanup(self);
          resolve();
        }
        function onEnd() {
          cleanup(self);
          resolve();
        }
        function onError(error) {
          cleanup(self);
          reject(error);
        }
        this.once("readable", onReadable);
        this.once("end", onEnd);
        this.once("error", onError);
        if (!this._readableState.reading) {
          this._readableState.needReadable = true;
          this._readableState.reading = true;
          this._read(this._readableState.highWaterMark);
          this._readableState.reading = false;
        }
      });
    }
  }
}

function consumeOneChunk(stream) {
  const state = stream._readableState;
  if (state.buffer.length === 0) {
    return null;
  }
  const chunk = state.buffer.shift();
  state.length -= bufferSize(chunk, state);
  return chunk;
}

function scheduleFlow(stream) {
  const state = stream._readableState;
  if (state._flowScheduled) {
    return;
  }
  state._flowScheduled = true;
  nextTick(function () {
    state._flowScheduled = false;
    if (state.flowing !== true) {
      return;
    }
    if (state.length === 0 && !state.ended) {
      if (!state.reading) {
        state.reading = true;
        stream._read(state.highWaterMark);
        state.reading = false;
      }
      return;
    }
    while (state.flowing === true && state.buffer.length > 0) {
      const value = consumeOneChunk(stream);
      if (value === null) {
        break;
      }
      stream.emit("data", value);
    }
    if (state.flowing === true && state.length === 0 && !state.ended &&
        !state.reading) {
      state.reading = true;
      stream._read(state.highWaterMark);
      state.reading = false;
    }
    if (state.length === 0 && state.ended) {
      scheduleEnd(stream);
    }
  });
}

function scheduleEnd(stream) {
  const state = stream._readableState;
  if (state.endEmitted || state._endScheduled) {
    return;
  }
  state._endScheduled = true;
  nextTick(function () {
    state._endScheduled = false;
    if (state.endEmitted) {
      return;
    }
    if (state.length > 0 && state.flowing === true) {
      return; // data still being delivered
    }
    state.endEmitted = true;
    stream.readable = false;
    stream.emit("end");
  });
}

/* ------------------------------------------------------------------------- */
/* Writable                                                                   */
/* ------------------------------------------------------------------------- */

function initWritable(stream, options) {
  options = options || {};
  stream._writableState = {
    objectMode: options.objectMode === true,
    highWaterMark:
      options.highWaterMark !== undefined
        ? options.highWaterMark
        : options.objectMode === true
        ? kDefaultObjectModeHighWaterMark
        : kDefaultHighWaterMark,
    decodeStrings: options.decodeStrings !== false,
    buffer: [],
    length: 0,
    writing: false,
    corked: 0,
    ended: false,
    finished: false,
    needDrain: false,
    destroyed: false,
    autoDestroy: options.autoDestroy !== false,
  };
  stream.writable = true;
  if (typeof options.write === "function") {
    stream._write = options.write;
  }
  if (typeof options.writev === "function") {
    stream._writev = options.writev;
  }
  if (typeof options.final === "function") {
    stream._final = options.final;
  }
}

function writableWrite(stream, chunk, encoding, callback) {
  const state = stream._writableState;
  if (typeof encoding === "function") {
    callback = encoding;
    encoding = undefined;
  }
  if (state.ended) {
    const error = makeError("ERR_STREAM_WRITE_AFTER_END", "write after end");
    nextTick(function () {
      if (typeof callback === "function") {
        callback(error);
      }
      stream.emit("error", error);
    });
    return false;
  }
  if (typeof chunk === "string") {
    if (state.decodeStrings) {
      chunk = Buffer.from(chunk, encoding || "utf8");
    }
  } else if (!state.objectMode && !(chunk instanceof Uint8Array)) {
    chunk = Buffer.from(chunk);
  }
  const size = state.objectMode ? 1 : chunk.length;
  state.buffer.push({ chunk: chunk, encoding: encoding, callback: callback, size: size });
  state.length += size;
  const ready = state.length < state.highWaterMark;
  if (!ready) {
    state.needDrain = true;
  }
  if (state.corked === 0) {
    nextTick(function () {
      flushWritable(stream);
    });
  }
  return ready;
}

function flushWritable(stream) {
  const state = stream._writableState;
  if (state.destroyed || state.writing) {
    return;
  }
  if (state.buffer.length === 0) {
    if (state.ended && !state.finished) {
      state.finished = true;
      const finish = function (error) {
        if (error) {
          stream.emit("error", error);
          return;
        }
        stream.writable = false;
        stream.emit("prefinish");
        stream.emit("finish");
        if (state.destroyed) {
          stream.emit("close");
        } else if (state.autoDestroy &&
                   (stream._readableState === undefined ||
                    stream._readableState.ended)) {
          nextTick(function () {
            stream.destroy();
          });
        }
      };
      if (typeof stream._final === "function") {
        stream._final(finish);
      } else {
        nextTick(function () {
          finish();
        });
      }
    }
    return;
  }
  state.writing = true;
  const entry = state.buffer.shift();
  state.length -= entry.size;
  const done = function (error) {
    state.writing = false;
    if (typeof entry.callback === "function") {
      entry.callback(error || null);
    }
    if (error) {
      stream.emit("error", error);
      stream.destroy();
      return;
    }
    if (state.needDrain && state.length < state.highWaterMark) {
      state.needDrain = false;
      stream.emit("drain");
    }
    flushWritable(stream);
  };
  stream._write(entry.chunk, entry.encoding || "buffer", done);
}

function writableEnd(stream, chunk, encoding, callback) {
  const state = stream._writableState;
  if (typeof chunk === "function") {
    callback = chunk;
    chunk = undefined;
  }
  if (typeof encoding === "function") {
    callback = encoding;
    encoding = undefined;
  }
  if (chunk !== undefined && chunk !== null) {
    writableWrite(stream, chunk, encoding);
  }
  if (state.ended) {
    return stream;
  }
  state.ended = true;
  if (typeof callback === "function") {
    stream.once("finish", callback);
  }
  if (state.corked === 0) {
    nextTick(function () {
      flushWritable(stream);
    });
  }
  return stream;
}

function writableCork(stream) {
  stream._writableState.corked++;
}

function writableUncork(stream) {
  const state = stream._writableState;
  if (state.corked > 0) {
    state.corked--;
  }
  if (state.corked === 0) {
    nextTick(function () {
      flushWritable(stream);
    });
  }
}

function writableDestroy(stream, error) {
  const state = stream._writableState;
  if (state.destroyed) {
    return stream;
  }
  state.destroyed = true;
  nextTick(function () {
    if (error) {
      stream.emit("error", error);
    }
    stream.emit("close");
  });
  return stream;
}

class Writable extends Stream {
  constructor(options) {
    super();
    initWritable(this, options);
  }

  get writableLength() {
    return this._writableState.length;
  }
  get writableHighWaterMark() {
    return this._writableState.highWaterMark;
  }
  get writableEnded() {
    return this._writableState.ended;
  }
  get writableFinished() {
    return this._writableState.finished;
  }
  get writableAborted() {
    return this.destroyed && !this.writableFinished;
  }
  get writableNeedDrain() {
    return this._writableState.needDrain;
  }
  get writableCorked() {
    return this._writableState.corked;
  }
  get writableObjectMode() {
    return this._writableState.objectMode;
  }
  get writableBuffer() {
    return this._writableState.buffer.slice();
  }
  get destroyed() {
    return this._writableState.destroyed;
  }

  _write(chunk, encoding, callback) {
    callback(makeError("ERR_METHOD_NOT_IMPLEMENTED", "The _write() method is not implemented"));
  }

  write(chunk, encoding, callback) {
    return writableWrite(this, chunk, encoding, callback);
  }

  end(chunk, encoding, callback) {
    return writableEnd(this, chunk, encoding, callback);
  }

  cork() {
    writableCork(this);
  }

  uncork() {
    writableUncork(this);
  }

  destroy(error) {
    return writableDestroy(this, error);
  }
}

/* ------------------------------------------------------------------------- */
/* Duplex, Transform, PassThrough                                            */
/* ------------------------------------------------------------------------- */

class Duplex extends Readable {
  constructor(options) {
    super(options);
    initWritable(this, options);
  }

  get writableLength() {
    return this._writableState.length;
  }
  get writableHighWaterMark() {
    return this._writableState.highWaterMark;
  }
  get writableEnded() {
    return this._writableState.ended;
  }
  get writableNeedDrain() {
    return this._writableState.needDrain;
  }
  get writableCorked() {
    return this._writableState.corked;
  }
  get writableObjectMode() {
    return this._writableState.objectMode;
  }
  get writableBuffer() {
    return this._writableState.buffer.slice();
  }
  get writableFinished() {
    return this._writableState.finished;
  }
  get writableAborted() {
    return this.destroyed && !this.writableFinished;
  }
  write(chunk, encoding, callback) {
    return writableWrite(this, chunk, encoding, callback);
  }
  end(chunk, encoding, callback) {
    return writableEnd(this, chunk, encoding, callback);
  }
  cork() {
    writableCork(this);
  }
  uncork() {
    writableUncork(this);
  }
  destroy(error) {
    if (this._writableState.destroyed || this._readableState.destroyed) {
      return this;
    }
    this._writableState.destroyed = true;
    this._readableState.destroyed = true;
    this._readableState.flowing = false;
    const self = this;
    nextTick(function () {
      if (error) {
        self.emit("error", error);
      }
      self.emit("close");
    });
    return this;
  }
}

class Transform extends Duplex {
  constructor(options) {
    super(options);
    options = options || {};
    if (typeof options.transform === "function") {
      this._transform = options.transform;
    }
    if (typeof options.flush === "function") {
      this._flushImpl = options.flush;
    }
  }

  _transform(chunk, encoding, callback) {
    callback(null, chunk);
  }

  _write(chunk, encoding, callback) {
    const self = this;
    this._transform(chunk, encoding, function (error, data) {
      if (data !== undefined && data !== null) {
        self.push(data);
      }
      callback(error || null);
    });
  }

  _final(callback) {
    const self = this;
    if (typeof this._flushImpl === "function") {
      this._flushImpl(function (error, data) {
        if (data !== undefined && data !== null) {
          self.push(data);
        }
        if (error) {
          callback(error);
          return;
        }
        self.push(null);
        callback();
      });
    } else {
      this.push(null);
      callback();
    }
  }
}

class PassThrough extends Transform {}

/* ------------------------------------------------------------------------- */
/* pipeline / finished                                                        */
/* ------------------------------------------------------------------------- */

function pipeline() {
  const streams = Array.prototype.slice.call(arguments);
  const callback = typeof streams[streams.length - 1] === "function" ? streams.pop() : null;
  if (streams.length < 2) {
    throw new TypeError("pipeline requires at least one stream and a destination");
  }
  let completed = false;
  let error = null;
  const destroyAll = function (cause) {
    for (let i = 0; i < streams.length; i++) {
      if (streams[i] && typeof streams[i].destroy === "function" && !streams[i].destroyed) {
        /* Destruction re-emits the cause; consume it so a stream whose error
         * listener already ran does not raise an unhandled 'error' event. */
        streams[i].once("error", function () {});
        streams[i].destroy(cause || undefined);
      }
    }
  };
  const finish = function (cause) {
    if (completed) {
      return;
    }
    completed = true;
    error = cause || null;
    if (error) {
      destroyAll(error);
    }
    if (callback) {
      callback(error);
    }
  };
  for (let i = 0; i < streams.length; i++) {
    const stream = streams[i];
    if (!stream) {
      finish(new TypeError("pipeline received an invalid stream"));
      return streams[0];
    }
    stream.once("error", function (cause) {
      finish(cause);
    });
  }
  for (let i = 0; i < streams.length - 1; i++) {
    streams[i].pipe(streams[i + 1]);
  }
  const last = streams[streams.length - 1];
  if (isReadable(last) && !isWritable(last)) {
    last.once("end", function () {
      finish(null);
    });
  } else {
    last.once("finish", function () {
      finish(null);
    });
  }
  return last;
}

function finished(stream, options, callback) {
  if (typeof options === "function") {
    callback = options;
    options = {};
  }
  const cleanup = function () {
    stream.removeListener("end", onEnd);
    stream.removeListener("finish", onFinish);
    stream.removeListener("error", onError);
    stream.removeListener("close", onClose);
  };
  let done = false;
  const complete = function (error) {
    if (done) {
      return;
    }
    done = true;
    cleanup();
    if (callback) {
      callback(error || null);
    }
  };
  function onEnd() {
    complete(null);
  }
  function onFinish() {
    complete(null);
  }
  function onError(error) {
    complete(error);
  }
  function onClose() {
    complete(null);
  }
  stream.once("end", onEnd);
  stream.once("finish", onFinish);
  stream.once("error", onError);
  stream.once("close", onClose);
  return function cleanupFinished() {
    done = true;
    cleanup();
  };
}

/* ES5-style constructor calls (X.call(this)) are used by legacy libraries.
 * Return a plain function wrapper that forwards new calls to the class and
 * copies initial state onto the caller-provided object. */
function callableConstructor(Ctor) {
  return new Proxy(Ctor, {
    apply: function (target, thisArg, args) {
      const instance = new target(...args);
      if (thisArg !== null && thisArg !== undefined && thisArg !== globalThis) {
        for (const key of Object.getOwnPropertyNames(instance)) {
          if (key !== "constructor") {
            thisArg[key] = instance[key];
          }
        }
      }
      return instance;
    },
  });
}

/* Node.js exposes the stream constructors as properties of the module. */
Stream.Stream = callableConstructor(Stream);
Stream.Readable = callableConstructor(Readable);
Stream.Writable = callableConstructor(Writable);

Stream.Readable.wrap = function wrap(readableStream, options) {
  const readable = new Stream.Readable(options || {});
  const source = readableStream;
  source.on("data", function (chunk) {
    if (readable.push(chunk) === false && typeof source.pause === "function") {
      source.pause();
    }
  });
  source.on("end", function () {
    readable.push(null);
  });
  source.on("error", function (error) {
    readable.destroy(error);
  });
  readable._read = function () {
    if (typeof source.resume === "function") {
      source.resume();
    }
  };
  readable._destroy = function (error, callback) {
    if (typeof source.destroy === "function") {
      source.destroy();
    }
    callback(error);
  };
  return readable;
};

function duplexPair(options) {
  options = options || {};
  let left = null;
  let right = null;
  left = new Stream.Duplex(Object.assign({}, options, {
    read: function () {},
    write: function (chunk, encoding, callback) {
      right.push(chunk);
      callback();
    },
    final: function (callback) {
      right.push(null);
      callback();
    },
  }));
  right = new Stream.Duplex(Object.assign({}, options, {
    read: function () {},
    write: function (chunk, encoding, callback) {
      left.push(chunk);
      callback();
    },
    final: function (callback) {
      left.push(null);
      callback();
    },
  }));
  return [left, right];
}

Stream.Readable.from = function from(iterable, options) {
  options = options || {};
  /* Node treats strings and buffers/typed arrays as a single chunk, not as
   * an iterator of characters/bytes. */
  const source = typeof iterable === "string" ||
    ArrayBuffer.isView(iterable) || iterable instanceof ArrayBuffer
    ? [iterable] : iterable;
  const iterator = source !== null && typeof source === "object" &&
    typeof source[Symbol.asyncIterator] === "function"
    ? source[Symbol.asyncIterator]()
    : source[Symbol.iterator]();
  return new Stream.Readable({
    objectMode: options.objectMode !== false,
    read: function () {
      const self = this;
      const result = iterator.next();
      if (result !== null && typeof result === "object" &&
          typeof result.then === "function") {
        result.then(
          function (step) {
            if (step.done) {
              self.push(null);
            } else {
              self.push(step.value);
            }
          },
          function (error) {
            self.destroy(error);
          }
        );
        return;
      }
      if (result.done) {
        self.push(null);
      } else {
        self.push(result.value);
      }
    },
  });
};

Readable.prototype.toArray = function toArray(options) {
  return Stream.Readable.toArray(this, options);
};

Stream.Readable.toArray = function toArray(stream, options) {
  options = options || {};
  const limit = typeof options.limit === "number" ? options.limit : Infinity;
  const chunks = [];
  return new Promise(function (resolve, reject) {
    stream.on("data", function (chunk) {
      chunks.push(chunk);
      if (chunks.length >= limit) {
        stream.destroy();
        resolve(chunks);
      }
    });
    stream.once("end", function () { resolve(chunks); });
    stream.once("error", reject);
  });
};

Stream.Readable.of = function of() {
  return Stream.Readable.from(Array.prototype.slice.call(arguments));
};

Stream.Readable.fromWeb = function fromWeb(webStream) {
  const reader = webStream.getReader();
  return new Stream.Readable({
    read: function () {
      const self = this;
      reader.read().then(
        function (result) {
          if (result.done) {
            self.push(null);
            return;
          }
          self.push(Buffer.isBuffer(result.value) ? result.value
                                                 : Buffer.from(result.value));
        },
        function (error) {
          self.destroy(error);
        }
      );
    },
  });
};

Stream.Readable.toWeb = function toWeb(nodeStream) {
  const web = require("node:stream/web");
  return new web.ReadableStream({
    start: function (controller) {
      nodeStream.on("data", function (chunk) {
        if (controller.desiredSize !== null) {
          controller.enqueue(chunk);
        }
      });
      nodeStream.on("end", function () {
        controller.close();
      });
      nodeStream.on("error", function (error) {
        controller.error(error);
      });
    },
    cancel: function () {
      if (typeof nodeStream.destroy === "function") {
        nodeStream.destroy();
      }
    },
  });
};

Stream.Writable.fromWeb = function fromWeb(webWritable) {
  const writer = webWritable.getWriter();
  return new Stream.Writable({
    write: function (chunk, encoding, callback) {
      writer.write(chunk).then(
        function () {
          callback();
        },
        function (error) {
          callback(error);
        }
      );
    },
    final: function (callback) {
      writer.close().then(
        function () {
          callback();
        },
        function (error) {
          callback(error);
        }
      );
    },
  });
};

Stream.Writable.toWeb = function toWeb(nodeWritable) {
  const web = require("node:stream/web");
  return new web.WritableStream({
    write: function (chunk) {
      return new Promise(function (resolve, reject) {
        nodeWritable.write(chunk, function (error) {
          if (error) {
            reject(error);
          } else {
            resolve();
          }
        });
      });
    },
    close: function () {
      return new Promise(function (resolve, reject) {
        nodeWritable.end(function (error) {
          if (error) {
            reject(error);
          } else {
            resolve();
          }
        });
      });
    },
    abort: function (reason) {
      if (typeof nodeWritable.destroy === "function") {
        nodeWritable.destroy(reason);
      }
    },
  });
};
Stream.Duplex = callableConstructor(Duplex);
Stream.Transform = callableConstructor(Transform);
Stream.PassThrough = callableConstructor(PassThrough);
Stream.pipeline = pipeline;
Stream.finished = finished;
Stream.isReadable = isReadable;
Stream.isWritable = isWritable;

Stream.duplexPair = duplexPair;

function compose() {
  const streams = Array.prototype.slice.call(arguments).filter(
    (stream) => stream !== null && stream !== undefined
  );
  if (streams.length === 0) {
    const passthrough = new Stream.PassThrough();
    return passthrough;
  }
  if (streams.length === 1) {
    return streams[0];
  }
  const first = streams[0];
  const last = streams[streams.length - 1];
  for (let i = 1; i < streams.length; i++) {
    streams[i - 1].pipe(streams[i]);
  }
  const duplex = new Stream.Duplex({
    read: function () {
      if (typeof last.resume === "function") {
        last.resume();
      }
    },
    write: function (chunk, encoding, callback) {
      if (first.write(chunk, encoding)) {
        callback();
      } else {
        first.once("drain", callback);
      }
    },
    final: function (callback) {
      first.end(callback);
    },
    destroy: function (error, callback) {
      for (const stream of streams) {
        if (typeof stream.destroy === "function" && !stream.destroyed) {
          stream.destroy();
        }
      }
      callback(error);
    },
  });
  last.on("data", function (chunk) {
    if (duplex.push(chunk) === false && typeof last.pause === "function") {
      last.pause();
    }
  });
  last.on("end", function () {
    duplex.push(null);
  });
  last.on("error", function (error) {
    duplex.destroy(error);
  });
  for (const stream of streams) {
    if (typeof stream.on === "function") {
      stream.on("error", function (error) {
        duplex.destroy(error);
      });
    }
  }
  return duplex;
}

Stream.compose = compose;
Stream.addAbortSignal = addAbortSignal;
Stream.getDefaultHighWaterMark = getDefaultHighWaterMark;
Stream.setDefaultHighWaterMark = setDefaultHighWaterMark;

/* Node's require('stream') is the callable Stream constructor itself. */
module.exports = Stream.Stream;
