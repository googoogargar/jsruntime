// node:assert — Node.js-compatible assertion module.
"use strict";

class AssertionError extends Error {
  constructor(options) {
    options = options || {};
    super(options.message);
    this.name = "AssertionError";
    this.code = "ERR_ASSERTION";
    this.actual = options.actual;
    this.expected = options.expected;
    this.operator = options.operator;
    if (options.cause !== undefined) {
      this.cause = options.cause;
    }
    this.diff = options.diff !== undefined ? options.diff : undefined;
    this.generatedMessage = options.generatedMessage !== undefined
      ? options.generatedMessage === true
      : options.message === undefined;
    if (options.stackStartFn && typeof Error.captureStackTrace === "function") {
      Error.captureStackTrace(this, options.stackStartFn);
    }
  }
}

function message(options, fallback) {
  if (options.message !== undefined) {
    return String(options.message);
  }
  return fallback;
}

function inspectValue(value) {
  if (typeof value === "string") {
    return JSON.stringify(value);
  }
  if (typeof value === "function") {
    return "[Function" + (value.name ? ": " + value.name : "") + "]";
  }
  if (value === null || typeof value !== "object") {
    return String(value);
  }
  try {
    return JSON.stringify(value);
  } catch (ignored) {
    return Object.prototype.toString.call(value);
  }
}

function failWith(operator, actual, expected, userMessage, ErrorType) {
  const actualText = inspectValue(actual);
  const expectedText = inspectValue(expected);
  const text =
    message({ message: userMessage }, "") ||
    operator +
      " failed: expected " +
      expectedText +
      " but received " +
      actualText;
  throw new (ErrorType || AssertionError)({
    message: text,
    actual: actual,
    expected: expected,
    operator: operator,
    generatedMessage: userMessage === undefined,
  });
}

/* ------------------------------------------------------------------------- */
/* Comparators                                                               */
/* ------------------------------------------------------------------------- */

function tagOf(value) {
  return Object.prototype.toString.call(value);
}

function primitiveEqual(actual, expected, strict) {
  if (strict) {
    return Object.is(actual, expected);
  }
  if (actual == expected) {
    return true;
  }
  return Number.isNaN(actual) && Number.isNaN(expected);
}

function deepEqual(actual, expected, strict, seen) {
  if (primitiveEqual(actual, expected, strict)) {
    return true;
  }
  if (actual === null || expected === null) {
    return false;
  }
  if (typeof actual !== "object" || typeof expected !== "object") {
    return false;
  }
  const tag = tagOf(actual);
  if (tag !== tagOf(expected)) {
    return false;
  }
  if (seen.has(actual)) {
    return seen.get(actual) === expected;
  }
  seen.set(actual, expected);

  switch (tag) {
    case "[object Date]":
      return Object.is(actual.getTime(), expected.getTime());
    case "[object RegExp]":
      return actual.source === expected.source && actual.flags === expected.flags;
    case "[object Array]": {
      if (actual.length !== expected.length) {
        return false;
      }
      for (let i = 0; i < actual.length; i++) {
        if (!deepEqual(actual[i], expected[i], strict, seen)) {
          return false;
        }
      }
      return true;
    }
    case "[object Map]": {
      if (actual.size !== expected.size) {
        return false;
      }
      for (const entry of actual) {
        if (!expected.has(entry[0])) {
          return false;
        }
        if (!deepEqual(entry[1], expected.get(entry[0]), strict, seen)) {
          return false;
        }
      }
      return true;
    }
    case "[object Set]": {
      if (actual.size !== expected.size) {
        return false;
      }
      for (const value of actual) {
        if (!expected.has(value)) {
          return false;
        }
      }
      return true;
    }
    default:
      break;
  }

  if (ArrayBuffer.isView(actual)) {
    if (actual.length !== expected.length) {
      return false;
    }
    if (actual.constructor !== expected.constructor) {
      return false;
    }
    for (let i = 0; i < actual.length; i++) {
      if (!Object.is(actual[i], expected[i])) {
        return false;
      }
    }
    return true;
  }

  if (strict && Object.getPrototypeOf(actual) !== Object.getPrototypeOf(expected)) {
    return false;
  }
  if (Array.isArray(actual) !== Array.isArray(expected)) {
    return false;
  }

  const actualKeys = Reflect.ownKeys(actual).filter((key) =>
    Object.prototype.propertyIsEnumerable.call(actual, key)
  );
  const expectedKeys = Reflect.ownKeys(expected).filter((key) =>
    Object.prototype.propertyIsEnumerable.call(expected, key)
  );
  if (actualKeys.length !== expectedKeys.length) {
    return false;
  }
  for (const key of actualKeys) {
    if (!Object.prototype.propertyIsEnumerable.call(expected, key)) {
      return false;
    }
    if (!deepEqual(actual[key], expected[key], strict, seen)) {
      return false;
    }
  }
  return true;
}

function deepCompare(actual, expected, strict, operator, userMessage) {
  if (!deepEqual(actual, expected, strict, new Map())) {
    failWith(operator, actual, expected, userMessage);
  }
}

/* ------------------------------------------------------------------------- */
/* Public API                                                                */
/* ------------------------------------------------------------------------- */

function ok(value, userMessage) {
  if (!value) {
    failWith("==", value, true, userMessage);
  }
}

function strictEqual(actual, expected, userMessage) {
  if (!Object.is(actual, expected)) {
    failWith("strictEqual", actual, expected, userMessage);
  }
}

function notStrictEqual(actual, expected, userMessage) {
  if (Object.is(actual, expected)) {
    failWith("notStrictEqual", actual, expected, userMessage);
  }
}

function equal(actual, expected, userMessage) {
  if (!primitiveEqual(actual, expected, false)) {
    failWith("==", actual, expected, userMessage);
  }
}

function notEqual(actual, expected, userMessage) {
  if (primitiveEqual(actual, expected, false)) {
    failWith("!=", actual, expected, userMessage);
  }
}

function deepStrictEqual(actual, expected, userMessage) {
  deepCompare(actual, expected, true, "deepStrictEqual", userMessage);
}

function partialMatch(actual, expected) {
  if (Object.is(actual, expected)) {
    return true;
  }
  if (actual === null || expected === null ||
      typeof actual !== "object" || typeof expected !== "object") {
    return false;
  }
  const expectedTag = tagOf(expected);
  if (expectedTag === "[object Date]") {
    return tagOf(actual) === expectedTag && actual.getTime() === expected.getTime();
  }
  if (expectedTag === "[object RegExp]") {
    return tagOf(actual) === expectedTag && actual.source === expected.source &&
      actual.flags === expected.flags;
  }
  if (Array.isArray(expected)) {
    if (!Array.isArray(actual) || actual.length < expected.length) {
      return false;
    }
    for (let i = 0; i < expected.length; i++) {
      if (!partialMatch(actual[i], expected[i])) {
        return false;
      }
    }
    return true;
  }
  if (expectedTag === "[object Map]") {
    if (tagOf(actual) !== expectedTag) {
      return false;
    }
    const entries = Array.from(actual.entries());
    for (const [key, value] of expected.entries()) {
      let matched = false;
      for (const [actualKey, actualValue] of entries) {
        if (partialMatch(actualKey, key) && partialMatch(actualValue, value)) {
          matched = true;
          break;
        }
      }
      if (!matched) {
        return false;
      }
    }
    return true;
  }
  if (expectedTag === "[object Set]") {
    if (tagOf(actual) !== expectedTag) {
      return false;
    }
    const values = Array.from(actual.values());
    for (const expectedValue of expected.values()) {
      let matched = false;
      for (const actualValue of values) {
        if (partialMatch(actualValue, expectedValue)) {
          matched = true;
          break;
        }
      }
      if (!matched) {
        return false;
      }
    }
    return true;
  }
  if (expectedTag === "[object Error]") {
    return tagOf(actual) === expectedTag && actual.message === expected.message &&
      actual.name === expected.name;
  }
  for (const key of Object.keys(expected)) {
    if (!(key in actual) || !partialMatch(actual[key], expected[key])) {
      return false;
    }
  }
  return true;
}

function partialDeepStrictEqual(actual, expected, userMessage) {
  if (!partialMatch(actual, expected)) {
    failWith("partialDeepStrictEqual", actual, expected, userMessage);
  }
}

function notDeepStrictEqual(actual, expected, userMessage) {
  if (deepEqual(actual, expected, true, new Map())) {
    failWith("notDeepStrictEqual", actual, expected, userMessage);
  }
}

function deepEqualLoose(actual, expected, userMessage) {
  deepCompare(actual, expected, false, "deepEqual", userMessage);
}

function notDeepEqual(actual, expected, userMessage) {
  if (deepEqual(actual, expected, false, new Map())) {
    failWith("notDeepEqual", actual, expected, userMessage);
  }
}

function expectedMatches(actual, expected) {
  if (expected === undefined) {
    return true;
  }
  if (typeof expected === "function") {
    return actual instanceof expected;
  }
  if (expected instanceof RegExp) {
    return expected.test(
      actual && typeof actual.message === "string"
        ? actual.message
        : String(actual)
    );
  }
  if (expected !== null && typeof expected === "object") {
    if (actual === null || typeof actual !== "object") {
      return false;
    }
    const keys = Reflect.ownKeys(expected);
    for (const key of keys) {
      if (!deepEqual(actual[key], expected[key], true, new Map())) {
        return false;
      }
    }
    return true;
  }
  return false;
}

function throws(fn, expected, userMessage) {
  if (typeof fn !== "function") {
    failWith("throws", typeof fn, "function", userMessage);
  }
  let caught = null;
  let didThrow = false;
  try {
    fn();
  } catch (error) {
    caught = error;
    didThrow = true;
  }
  if (!didThrow) {
    failWith("throws", undefined, expected, userMessage);
  }
  if (!expectedMatches(caught, expected)) {
    failWith("throws", caught, expected, userMessage);
  }
  return caught;
}

function doesNotThrow(fn, expected, userMessage) {
  if (typeof fn !== "function") {
    failWith("doesNotThrow", typeof fn, "function", userMessage);
  }
  try {
    fn();
  } catch (error) {
    failWith("doesNotThrow", error, expected, userMessage);
  }
}

function rejects(promiseOrFunction, expected, userMessage) {
  const promise =
    typeof promiseOrFunction === "function" ? promiseOrFunction() : promiseOrFunction;
  if (promise === null || typeof promise.then !== "function") {
    return Promise.reject(
      new AssertionError({
        message: message({ message: userMessage }, 'The argument must be a Promise or a function returning a Promise'),
        operator: "rejects",
      })
    );
  }
  return promise.then(
    function (value) {
      failWith("rejects", value, expected, userMessage);
    },
    function (error) {
      if (!expectedMatches(error, expected)) {
        failWith("rejects", error, expected, userMessage);
      }
      return error;
    }
  );
}

function doesNotReject(promiseOrFunction, expected, userMessage) {
  const promise =
    typeof promiseOrFunction === "function" ? promiseOrFunction() : promiseOrFunction;
  if (promise === null || typeof promise.then !== "function") {
    return Promise.reject(
      new AssertionError({
        message: message(
          { message: userMessage },
          "The argument must be a Promise or a function returning a Promise"
        ),
        operator: "doesNotReject",
      })
    );
  }
  return promise.catch(function (error) {
    failWith("doesNotReject", error, expected, userMessage);
  });
}

function match(value, regexp, userMessage) {
  if (!(regexp instanceof RegExp)) {
    failWith("match", typeof regexp, "RegExp", userMessage);
  }
  if (!regexp.test(String(value))) {
    failWith("match", value, regexp, userMessage);
  }
}

function doesNotMatch(value, regexp, userMessage) {
  if (!(regexp instanceof RegExp)) {
    failWith("doesNotMatch", typeof regexp, "RegExp", userMessage);
  }
  if (regexp.test(String(value))) {
    failWith("doesNotMatch", value, regexp, userMessage);
  }
}


class CallTracker {
  constructor() {
    this._calls = [];
    this._disabled = false;
  }

  calls(fn, exact) {
    if (typeof fn !== "function") {
      throw new TypeError('The "fn" argument must be a function');
    }
    const record = { fn: fn, exact: exact, count: 0 };
    this._calls.push(record);
    const self = this;
    return function tracked() {
      if (!self._disabled) {
        record.count++;
      }
      return fn.apply(this, arguments);
    };
  }

  verify() {
    if (this._disabled) {
      return;
    }
    const failures = [];
    for (const record of this._calls) {
      if (record.exact === undefined) {
        continue;
      }
      if (record.count !== record.exact) {
        failures.push(record.count + " !== " + record.exact);
      }
    }
    if (failures.length > 0) {
      throw new AssertionError({
        message: "CallTracker verification failed: " + failures.join(", "),
        operator: "CallTracker.verify",
      });
    }
  }

  report() {
    const out = [];
    for (const record of this._calls) {
      out.push({ fn: record.fn.name, timesCalled: record.count,
                 expectedCalls: record.exact });
    }
    return out;
  }

  reset() {
    for (const record of this._calls) {
      record.count = 0;
    }
  }
}

function fail(actual, expected, userMessage, operator) {
  if (arguments.length === 1 && actual instanceof Error) {
    throw actual;
  }
  let options = null;
  let userValue = userMessage;
  if (arguments.length === 2 && expected !== null &&
      typeof expected === "object" && !(expected instanceof Error) &&
      "cause" in expected) {
    options = expected;
  }
  let message;
  let op = "fail";
  if (arguments.length <= 1) {
    message = actual === undefined ? "Failed" : String(actual);
  } else {
    op = operator === undefined ? "fail" : String(operator);
    message = userMessage === undefined
      ? op + " failed: expected " + inspectValue(expected) +
        " but received " + inspectValue(actual)
      : String(userValue);
  }
  const error = new AssertionError({
    message: message,
    actual: arguments.length > 1 ? actual : undefined,
    expected: arguments.length > 1 ? expected : undefined,
    operator: op,
  });
  error.generatedMessage = userMessage === undefined;
  if (options !== null && options.cause !== undefined) {
    error.cause = options.cause;
  }
  throw error;
}

function ifError(error) {
  if (error === null || error === undefined) {
    return;
  }
  if (error instanceof Error) {
    throw error;
  }
  throw new AssertionError({
    message: "ifError got unwanted exception: " + inspectValue(error),
    actual: error,
    expected: null,
    operator: "ifError",
  });
}

function assert(value, userMessage) {
  ok(value, userMessage);
}

assert.ok = ok;
assert.equal = equal;
assert.notEqual = notEqual;
assert.strictEqual = strictEqual;
assert.notStrictEqual = notStrictEqual;
assert.deepEqual = deepEqualLoose;
assert.notDeepEqual = notDeepEqual;
assert.deepStrictEqual = deepStrictEqual;
assert.partialDeepStrictEqual = partialDeepStrictEqual;
assert.notDeepStrictEqual = notDeepStrictEqual;
assert.throws = throws;
assert.doesNotThrow = doesNotThrow;
assert.rejects = rejects;
assert.doesNotReject = doesNotReject;
assert.match = match;
assert.doesNotMatch = doesNotMatch;
assert.fail = fail;
assert.ifError = ifError;
assert.AssertionError = AssertionError;
assert.CallTracker = CallTracker;

const strict = function strict(value, userMessage) {
  ok(value, userMessage);
};
strict.ok = ok;
strict.equal = strictEqual;
strict.notEqual = notStrictEqual;
strict.strictEqual = strictEqual;
strict.notStrictEqual = notStrictEqual;
strict.deepEqual = deepStrictEqual;
strict.notDeepEqual = notDeepStrictEqual;
strict.deepStrictEqual = deepStrictEqual;
strict.notDeepStrictEqual = notDeepStrictEqual;
strict.partialDeepStrictEqual = partialDeepStrictEqual;
strict.throws = throws;
strict.doesNotThrow = doesNotThrow;
strict.rejects = rejects;
strict.doesNotReject = doesNotReject;
strict.match = match;
strict.doesNotMatch = doesNotMatch;
strict.fail = fail;
strict.ifError = ifError;
strict.AssertionError = AssertionError;
strict.CallTracker = CallTracker;
strict.strict = strict;
assert.strict = strict;

module.exports = assert;
