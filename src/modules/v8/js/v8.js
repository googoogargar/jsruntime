// node:v8 — degraded stub: exposes the API surface with inert data.
"use strict";

function heapStatistics() {
  return {
    total_heap_size: 0,
    total_heap_size_executable: 0,
    total_physical_size: 0,
    total_available_size: 0,
    used_heap_size: 0,
    heap_size_limit: 0,
    malloced_memory: 0,
    peak_malloced_memory: 0,
    does_zap_garbage: 0,
    number_of_native_contexts: 0,
    number_of_detached_contexts: 0,
  };
}

function getHeapStatistics() {
  return heapStatistics();
}

function getHeapSpaceStatistics() {
  return [];
}

function getHeapCodeStatistics() {
  return {
    code_and_metadata_size: 0,
    bytecode_and_metadata_size: 0,
    external_script_source_size: 0,
    cpu_profiler_metadata_size: 0,
  };
}

function setFlagsFromString() {}

function serialize() {
  return Buffer.alloc(0);
}

function deserialize() {
  return undefined;
}

function cachedDataVersionTag() {
  return 0;
}

function writeHeapSnapshot() {
  return "heap.heapsnapshot";
}

module.exports = {
  getHeapStatistics: getHeapStatistics,
  getHeapSpaceStatistics: getHeapSpaceStatistics,
  getHeapCodeStatistics: getHeapCodeStatistics,
  setFlagsFromString: setFlagsFromString,
  serialize: serialize,
  deserialize: deserialize,
  cachedDataVersionTag: cachedDataVersionTag,
  writeHeapSnapshot: writeHeapSnapshot,
};
