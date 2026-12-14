// node:cluster — degraded stub on a runtime without real OS threads.
"use strict";
const { EventEmitter } = require("node:events");
const { Worker } = require("node:worker_threads");
const cluster = new EventEmitter();
cluster.isPrimary = true;
cluster.isMaster = true;
cluster.worker = null;
cluster.workers = {};
cluster.settings = {};
cluster.schedulingPolicy = 0;
cluster.SCHED_RR = 0;
cluster.SCHED_NONE = 1;
cluster.setupPrimary = function () {};
cluster.setupMaster = cluster.setupPrimary;
cluster.disconnect = function (callback) {
  if (typeof callback === "function") process.nextTick(callback);
};
cluster.fork = function () {
  const worker = new Worker(process.argv[1] || "", { eval: false });
  return worker;
};
module.exports = cluster;
