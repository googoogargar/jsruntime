// node:perf_hooks — degraded implementation (marks/measures, no sampling).
"use strict";

const { EventEmitter } = require("node:events");
const process = require("node:process");

const timeOrigin = Date.now();

function nowMs() {
  return Number(process.hrtime.bigint()) / 1000000;
}

class Performance extends EventEmitter {
  constructor() {
    super();
    this._marks = new Map();
    this._measures = [];
  }

  now() {
    return nowMs();
  }

  get timeOrigin() {
    return timeOrigin;
  }

  get nodeTiming() {
    const now = nowMs();
    return {
      name: "node",
      entryType: "node",
      startTime: 0,
      duration: now,
      timeOrigin: timeOrigin,
      bootstrap: 0,
      roSetupComplete: 0,
      startExecution: 0,
      ioSetupComplete: 0,
      v8Start: 0,
      environmentReady: 0,
      loopStart: 0,
      uvStart: 0,
    };
  }

  eventLoopUtilization(util1, util2) {
    const active = util2 !== undefined
      ? Math.max(0, (util2.active || 0) - (util1 && util1.active || 0))
      : 0;
    const idle = util2 !== undefined
      ? Math.max(0, (util2.idle || 0) - (util1 && util1.idle || 0))
      : 0;
    const total = active + idle;
    return { active: active, idle: idle, utilization: total > 0 ? active / total : 0 };
  }

  mark(name, options) {
    this._marks.set(String(name), {
      name: String(name),
      entryType: "mark",
      startTime: nowMs(),
      duration: 0,
      detail: options !== undefined ? options.detail : undefined,
    });
  }

  measure(name, startOrOptions, endMark) {
    let start = 0;
    let detail;
    if (typeof startOrOptions === "string") {
      const mark = this._marks.get(startOrOptions);
      start = mark !== undefined ? mark.startTime : 0;
    } else if (startOrOptions !== null && typeof startOrOptions === "object") {
      start = typeof startOrOptions.start === "number" ? startOrOptions.start : 0;
      detail = startOrOptions.detail;
    }
    let end = nowMs();
    if (typeof endMark === "string") {
      const mark = this._marks.get(endMark);
      end = mark !== undefined ? mark.startTime : nowMs();
    }
    const entry = {
      name: String(name),
      entryType: "measure",
      startTime: start,
      duration: end - start,
      detail: detail,
    };
    this._measures.push(entry);
    this.emit("measure", entry);
  }

  getEntries() {
    const entries = [];
    for (const value of this._marks.values()) {
      entries.push(value);
    }
    return entries.concat(this._measures).sort(function (a, b) {
      return a.startTime - b.startTime;
    });
  }

  getEntriesByName(name, type) {
    return this.getEntries().filter(function (entry) {
      return entry.name === name && (type === undefined || entry.entryType === type);
    });
  }

  getEntriesByType(type) {
    return this.getEntries().filter(function (entry) {
      return entry.entryType === type;
    });
  }

  clearMarks(name) {
    if (name === undefined) {
      this._marks.clear();
    } else {
      this._marks.delete(String(name));
    }
  }

  clearMeasures(name) {
    if (name === undefined) {
      this._measures = [];
    } else {
      this._measures = this._measures.filter(function (entry) {
        return entry.name !== name;
      });
    }
  }

  toJSON() {
    return { timeOrigin: timeOrigin, entries: this.getEntries() };
  }
}

const performance = new Performance();

class PerformanceObserver {
  constructor(callback) {
    this._callback = callback;
  }
  observe() {}
  disconnect() {}
  takeRecords() {
    return [];
  }
}

function monitorEventLoopDelay() {
  return {
    enable() {},
    disable() {},
    reset() {},
    mean: 0,
    min: 0,
    max: 0,
    stddev: 0,
    percentile() {
      return 0;
    },
  };
}

function createHistogram() {
  return monitorEventLoopDelay();
}

function eventLoopUtilization() {
  return { idle: 0, active: 0, utilization: 0 };
}

module.exports = {
  performance: performance,
  PerformanceObserver: PerformanceObserver,
  monitorEventLoopDelay: monitorEventLoopDelay,
  createHistogram: createHistogram,
  eventLoopUtilization: eventLoopUtilization,
  constants: {
    NODE_PERFORMANCE_ENTRY_TYPE_GC: "gc",
    NODE_PERFORMANCE_ENTRY_TYPE_HTTP: "http",
    NODE_PERFORMANCE_ENTRY_TYPE_HTTP2: "http2",
    NODE_PERFORMANCE_ENTRY_TYPE_NET: "net",
    NODE_PERFORMANCE_ENTRY_TYPE_DNS: "dns",
    NODE_PERFORMANCE_ENTRY_TYPE_FUNCTION: "function",
    NODE_PERFORMANCE_ENTRY_TYPE_MARK: "mark",
    NODE_PERFORMANCE_ENTRY_TYPE_MEASURE: "measure",
    NODE_PERFORMANCE_ENTRY_TYPE_RESOURCE: "resource",
  },
};
