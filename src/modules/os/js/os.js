// node:os — operating system information (POSIX/Android platform differences).
"use strict";

const native = globalThis.__jsrt_os;

const os = {
  EOL: "\n",
  devNull: "/dev/null",
  platform: native.platform(),
  arch: native.arch(),
  type: native.uname(0),
  release: native.uname(1),
  version: native.uname(2),
  machine: native.uname(3),
  hostname: native.hostname(),
  constants: {
    signals: native.signals(),
  },

  homedir: function homedir() {
    return native.homedir();
  },
  tmpdir: function tmpdir() {
    return native.tmpdir();
  },
  totalmem: function totalmem() {
    return native.totalmem();
  },
  freemem: function freemem() {
    return native.freemem();
  },
  uptime: function uptime() {
    return native.uptime();
  },
  loadavg: function loadavg() {
    return native.loadavg();
  },
  cpus: function cpus() {
    return native.cpus();
  },
  availableParallelism: function availableParallelism() {
    return native.availableParallelism();
  },
  endianness: function endianness() {
    return native.endianness();
  },
  userInfo: function userInfo() {
    return native.userInfo();
  },
  networkInterfaces: function networkInterfaces() {
    return native.networkInterfaces();
  },
};

module.exports = os;
