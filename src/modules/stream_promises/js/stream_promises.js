// node:stream/promises — promise-based stream utilities.
"use strict";

const stream = require("node:stream");

function pipeline() {
  const streams = Array.prototype.slice.call(arguments);
  return new Promise(function (resolve, reject) {
    stream.pipeline.apply(
      stream,
      streams.concat([
        function (error, value) {
          if (error) {
            reject(error);
          } else {
            resolve(value);
          }
        },
      ])
    );
  });
}

function finished(input) {
  return new Promise(function (resolve, reject) {
    stream.finished(input, function (error) {
      if (error) {
        reject(error);
      } else {
        resolve();
      }
    });
  });
}

module.exports = {
  pipeline: pipeline,
  finished: finished,
};
