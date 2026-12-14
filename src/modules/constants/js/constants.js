// node:constants — legacy alias merging fs and os constants (Node compatibility).
"use strict";
const fs = require("node:fs");
const os = require("node:os");
module.exports = Object.assign({}, fs.constants, os.constants);
