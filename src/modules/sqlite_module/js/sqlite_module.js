// node:sqlite — SQLite via the bundled amalgamation.
//
// DatabaseSync/StatementSync mirror Node's synchronous node:sqlite surface.
// Asynchronous helpers (execAsync/runAsync/getAsync/allAsync) are a runtime
// extension that submits the work to the general thread pool.
"use strict";

const native = globalThis.__jsrt_sqlite;

function normalizeValue(value) {
  if (value instanceof ArrayBuffer) {
    return new Uint8Array(value);
  }
  return value;
}

function normalizeRow(row) {
  if (row === null || typeof row !== "object") {
    return row;
  }
  const keys = Object.keys(row);
  for (let i = 0; i < keys.length; i++) {
    row[keys[i]] = normalizeValue(row[keys[i]]);
  }
  return row;
}

function normalizeRows(rows) {
  if (Array.isArray(rows)) {
    for (let i = 0; i < rows.length; i++) {
      normalizeRow(rows[i]);
    }
  }
  return rows;
}

class StatementSync {
  constructor(database, id, sql) {
    this._database = database;
    this._id = id;
    this._sql = sql;
    this._closed = false;
  }

  get sql() {
    return this._sql;
  }

  _ensureOpen() {
    if (this._closed) {
      throw new Error("The statement has been finalized");
    }
  }

  run(...params) {
    this._ensureOpen();
    return native.run(this._id, params);
  }

  get(...params) {
    this._ensureOpen();
    return normalizeRow(native.get(this._id, params));
  }

  all(...params) {
    this._ensureOpen();
    return normalizeRows(native.all(this._id, params));
  }

  *iterate(...params) {
    this._ensureOpen();
    for (const row of normalizeRows(native.all(this._id, params))) {
      yield row;
    }
  }

  columns() {
    this._ensureOpen();
    return native.columns(this._id);
  }

  get expandedSQL() {
    this._ensureOpen();
    return native.expandedSql(this._id);
  }

  get sourceSQL() {
    return this._sql;
  }

  setReadBigInts(enabled) {
    this._readBigInts = enabled === true;
    return this;
  }

  setAllowBareNamedParameters(enabled) {
    this._allowBareNamedParameters = enabled !== false;
    return this;
  }

  close() {
    if (this._closed) {
      return;
    }
    this._closed = true;
    native.finalize(this._id);
  }

  [Symbol.dispose]() {
    this.close();
  }
}

class DatabaseSync {
  constructor(path, options) {
    options = options || {};
    this._id = native.open(String(path), options.readOnly === true);
    this._statements = [];
    this._open = true;
    this._path = String(path);
    this.readOnly = options.readOnly === true;
  }

  get isOpen() {
    return this._open;
  }

  open() {
    if (!this._open) {
      this._id = native.open(this._path, this.readOnly);
      this._open = true;
    }
    return this;
  }

  get isTransaction() {
    this._ensureOpen();
    return native.isTransaction(this._id);
  }

  location() {
    this._ensureOpen();
    return this._path;
  }

  _ensureOpen() {
    if (!this._open) {
      throw new Error("The database is closed");
    }
  }

  exec(sql) {
    this._ensureOpen();
    native.exec(this._id, String(sql));
    return this;
  }

  prepare(sql) {
    this._ensureOpen();
    const id = native.prepare(this._id, String(sql));
    const statement = new StatementSync(this, id, String(sql));
    this._statements.push(statement);
    return statement;
  }

  close() {
    if (!this._open) {
      return;
    }
    for (let i = 0; i < this._statements.length; i++) {
      this._statements[i].close();
    }
    this._statements = [];
    native.close(this._id);
    this._open = false;
  }

  /* Runtime extension: asynchronous helpers use the general thread pool. */
  aggregate(name, options, aggregate) {
    this._ensureOpen();
    if (aggregate === undefined && options !== null &&
        typeof options === "object" && typeof options.step === "function") {
      aggregate = options;
      options = {};
    }
    options = options || {};
    if (aggregate === null || typeof aggregate !== "object" ||
        typeof aggregate.step !== "function") {
      const error = new TypeError('The "aggregate" argument must provide step()');
      error.code = "ERR_INVALID_ARG_TYPE";
      throw error;
    }
    const start = aggregate.start;
    const result = typeof aggregate.result === "function"
      ? aggregate.result
      : function identity(value) { return value; };
    const nargs = options.varargs === true
      ? -1
      : options.length !== undefined ? Number(options.length)
        : Math.max(0, aggregate.step.length - 1);
    native.registerAggregate(this._id, String(name), nargs,
                             options.deterministic === true,
                             options.useBigIntArguments === true,
                             start, aggregate.step, result);
    return this;
  }

  function(name, options, callback) {
    this._ensureOpen();
    if (typeof options === "function") {
      callback = options;
      options = {};
    }
    options = options || {};
    if (typeof callback !== "function") {
      const error = new TypeError('The "function" argument must be a function');
      error.code = "ERR_INVALID_ARG_TYPE";
      throw error;
    }
    const nargs = options.varargs === true
      ? -1
      : options.length !== undefined ? Number(options.length) : callback.length;
    native.registerFunction(this._id, String(name), nargs,
                            options.deterministic === true,
                            options.useBigIntArguments === true,
                            callback);
    return this;
  }

  backup(destination) {
    this._ensureOpen();
    const escaped = String(destination).replace(/'/g, "''");
    return this.execAsync("VACUUM INTO '" + escaped + "'");
  }

  async execAsync(sql) {
    this._ensureOpen();
    await native.execAsync(this._id, String(sql));
  }

  async runAsync(sql, params) {
    this._ensureOpen();
    return native.runAsync(this._id, String(sql), params || []);
  }

  async getAsync(sql, params) {
    this._ensureOpen();
    return normalizeRow(await native.getAsync(this._id, String(sql), params || []));
  }

  async allAsync(sql, params) {
    this._ensureOpen();
    return normalizeRows(await native.allAsync(this._id, String(sql), params || []));
  }

  [Symbol.dispose]() {
    this.close();
  }
}

module.exports = {
  DatabaseSync: DatabaseSync,
  StatementSync: StatementSync,
  constants: {},
};
