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

module.exports = {
  iterate: iterate,
  values: values,
  collect: collect,
  map: map,
};
