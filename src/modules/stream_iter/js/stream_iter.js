// node:stream/iter — iterator helpers over readable streams.
//
// Runtime extension for the specification's "stream/iter" subproject: exposes
// the stream's async iterator directly plus small collection helpers. It is a
// thin layer on node:stream and only depends on its documented async iteration
// protocol.
"use strict";

function asyncIterator(stream) {
  if (stream === null || stream === undefined || typeof stream[Symbol.asyncIterator] !== "function") {
    throw new TypeError('The "stream" argument must be an async iterable stream');
  }
  return stream[Symbol.asyncIterator]();
}

function iterate(stream) {
  return asyncIterator(stream);
}

function values(stream) {
  return asyncIterator(stream);
}

async function collect(stream) {
  const chunks = [];
  for await (const chunk of stream) {
    chunks.push(chunk);
  }
  return chunks;
}

async function map(stream, transform) {
  if (typeof transform !== "function") {
    throw new TypeError('The "transform" argument must be of type function');
  }
  const output = [];
  for await (const chunk of stream) {
    output.push(transform(chunk));
  }
  return output;
}


async function filter(stream, predicate) {
  if (typeof predicate !== "function") {
    throw new TypeError('The "predicate" argument must be of type function');
  }
  const output = [];
  let index = 0;
  for await (const chunk of stream) {
    if (await predicate(chunk, index++)) {
      output.push(chunk);
    }
  }
  return output;
}

async function toArray(stream) {
  return collect(stream);
}

async function reduce(stream, reducer, initialValue) {
  if (typeof reducer !== "function") {
    throw new TypeError('The "reducer" argument must be of type function');
  }
  let accumulated;
  let hasValue = arguments.length >= 3;
  if (hasValue) {
    accumulated = initialValue;
  }
  let index = 0;
  for await (const chunk of stream) {
    if (!hasValue) {
      accumulated = chunk;
      hasValue = true;
    } else {
      accumulated = await reducer(accumulated, chunk, index);
    }
    index++;
  }
  if (!hasValue) {
    throw new TypeError("Reduce of an empty iterable with no initial value");
  }
  return accumulated;
}

async function forEach(stream, callback) {
  if (typeof callback !== "function") {
    throw new TypeError('The "callback" argument must be of type function');
  }
  let index = 0;
  for await (const chunk of stream) {
    await callback(chunk, index++);
  }
}

async function* flatMap(stream, transform) {
  if (typeof transform !== "function") {
    throw new TypeError('The "transform" argument must be of type function');
  }
  let index = 0;
  for await (const chunk of stream) {
    const mapped = await transform(chunk, index++);
    for await (const inner of mapped) {
      yield inner;
    }
  }
}

async function* take(stream, count) {
  const limit = Number(count);
  if (!Number.isInteger(limit) || limit <= 0) {
    return;
  }
  let taken = 0;
  for await (const chunk of stream) {
    yield chunk;
    if (++taken >= limit) {
      return;
    }
  }
}

async function* drop(stream, count) {
  const limit = Number(count);
  let skipped = 0;
  for await (const chunk of stream) {
    if (skipped < limit) {
      skipped++;
      continue;
    }
    yield chunk;
  }
}

async function some(stream, predicate) {
  let index = 0;
  for await (const chunk of stream) {
    if (await predicate(chunk, index++)) {
      return true;
    }
  }
  return false;
}

async function every(stream, predicate) {
  let index = 0;
  for await (const chunk of stream) {
    if (!(await predicate(chunk, index++))) {
      return false;
    }
  }
  return true;
}

async function find(stream, predicate) {
  let index = 0;
  for await (const chunk of stream) {
    if (await predicate(chunk, index++)) {
      return chunk;
    }
  }
  return undefined;
}

module.exports = {
  iterate: iterate,
  values: values,
  collect: collect,
  map: map,
  filter: filter,
  toArray: toArray,
  reduce: reduce,
  forEach: forEach,
  flatMap: flatMap,
  take: take,
  drop: drop,
  some: some,
  every: every,
  find: find,
};
