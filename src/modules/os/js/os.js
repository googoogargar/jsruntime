// node:os — operating system information (POSIX/Android platform differences).
"use strict";

const native = globalThis.__jsrt_os;

const os = {
  EOL: "\n",
  devNull: "/dev/null",
  platform: function platform() { return native.platform(); },
  arch: function arch() { return native.arch(); },
  type: function type() { return native.uname(0); },
  release: function release() { return native.uname(1); },
  version: function version() { return native.uname(2); },
  machine: function machine() { return native.uname(3); },
  hostname: function hostname() { return native.hostname(); },
  constants: {
    signals: native.signals(),
    errno: {
      E2BIG: 7, EACCES: 13, EADDRINUSE: 98, EADDRNOTAVAIL: 99,
      EAFNOSUPPORT: 97, EAGAIN: 11, EALREADY: 114, EBADF: 9, EBUSY: 16,
      ECANCELED: 125, ECHILD: 10, ECONNABORTED: 103, ECONNREFUSED: 111,
      ECONNRESET: 104, EDEADLK: 35, EDESTADDRREQ: 89, EDOM: 33, EEXIST: 17,
      EFAULT: 14, EFBIG: 27, EHOSTUNREACH: 113, EINTR: 4, EINVAL: 22,
      EIO: 5, EISDIR: 21, ELOOP: 40, EMFILE: 24, EMLINK: 31, EMSGSIZE: 90,
      ENAMETOOLONG: 36, ENETDOWN: 100, ENETUNREACH: 101, ENFILE: 23,
      ENOBUFS: 105, ENODEV: 19, ENOENT: 2, ENOEXEC: 8, ENOLCK: 37,
      ENOMEM: 12, ENOSPC: 28, ENOSYS: 38, ENOTDIR: 20, ENOTEMPTY: 39,
      ENOTSUP: 95, ENOTTY: 25, ENXIO: 6, EOPNOTSUPP: 95, EOVERFLOW: 75,
      EPERM: 1, EPIPE: 32, EPROTO: 71, EPROTONOSUPPORT: 93, EPROTOTYPE: 91,
      ERANGE: 34, EROFS: 30, ESPIPE: 29, ESRCH: 3, ETIMEDOUT: 110,
      ETXTBSY: 26, EXDEV: 18,
      EAI_AGAIN: -3, EAI_BADFLAGS: -10, EAI_FAIL: -4, EAI_FAMILY: -9,
      EAI_MEMORY: -6, EAI_NONAME: -2, EAI_OVERFLOW: -12,
      EAI_SERVICE: -8, EAI_SOCKTYPE: -7, EAI_SYSTEM: -11,
    },
    priority: {
      PRIORITY_LOW: 19,
      PRIORITY_BELOW_NORMAL: 10,
      PRIORITY_NORMAL: 0,
      PRIORITY_ABOVE_NORMAL: -5,
      PRIORITY_HIGH: -10,
      PRIORITY_HIGHEST: -20,
    },
    dlopen: {
      RTLD_LAZY: 1,
      RTLD_NOW: 2,
      RTLD_GLOBAL: 0x100,
      RTLD_LOCAL: 0,
    },
  },

  getPriority: function getPriority(pid) {
    return native.getPriority(pid === undefined ? 0 : Number(pid));
  },
  setPriority: function setPriority(priority, pid) {
    native.setPriority(Number(priority), pid === undefined ? 0 : Number(pid));
  },
  homedir: function homedir() {
    return native.homedir();
  },
  tmpdir: function tmpdir() {
    const env = globalThis.process !== undefined ? globalThis.process.env : null;
    if (env !== null && env !== undefined) {
      if (env.TMPDIR) return String(env.TMPDIR);
      if (env.TMP) return String(env.TMP);
      if (env.TEMP) return String(env.TEMP);
    }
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
    const result = native.networkInterfaces();
    for (const name of Object.keys(result)) {
      for (const entry of result[name]) {
        if (entry.cidr !== null && entry.cidr !== undefined) {
          continue;
        }
        const netmask = entry.netmask;
        if (typeof netmask !== "string" || netmask === "") {
          continue;
        }
        const parts = entry.family === "IPv4"
          ? netmask.split(".")
          : null;
        let prefix = -1;
        if (parts === null && entry.family === "IPv6") {
          const groups = netmask.split(":");
          let bits = 0;
          for (const group of groups) {
            if (group === "") {
              continue;
            }
            const value = parseInt(group, 16);
            if (!Number.isFinite(value)) {
              bits = -1;
              break;
            }
            for (let bit = 15; bit >= 0; bit--) {
              if ((value & (1 << bit)) !== 0) {
                bits++;
              } else {
                bit = -1;
                break;
              }
            }
            if (bits < 0) {
              break;
            }
          }
          prefix = bits >= 0 && bits <= 128 ? bits : -1;
        } else if (parts !== null && parts.length === 4) {
          let bits = 0;
          for (const part of parts) {
            const value = Number(part);
            if (!Number.isFinite(value)) {
              bits = -1;
              break;
            }
            for (let bit = 7; bit >= 0; bit--) {
              if ((value & (1 << bit)) !== 0) {
                bits++;
              } else {
                bit = -1;
                break;
              }
            }
            if (bits < 0) {
              break;
            }
          }
          prefix = bits >= 0 && bits <= 32 ? bits : -1;
        }
        if (prefix >= 0 && typeof entry.address === "string") {
          entry.cidr = entry.address + "/" + prefix;
        }
      }
    }
    return result;
  },
};

module.exports = os;
