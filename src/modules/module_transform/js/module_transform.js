// node:module_transform — TypeScript type stripping for the module loader.
//
// Uses the bundled acorn + acorn-typescript parser and blanks type-only source
// ranges (interfaces, type aliases, annotations, generics, as/satisfies,
// non-null assertions, type-only imports/exports). Enum declarations are
// rejected because they require a runtime transform.
"use strict";

const { acorn, tsPlugin } = require("node:acorn_typescript");
const Parser = acorn.Parser.extend(tsPlugin());

const BLANK_NODES = new Set([
  "TSInterfaceDeclaration",
  "TSTypeAliasDeclaration",
  "TSDeclareFunction",
  "TSModuleDeclaration",
  "TSImportEqualsDeclaration",
]);

const TYPE_FIELDS = [
  "typeAnnotation",
  "returnType",
  "typeParameters",
  "typeArguments",
  "superTypeParameters",
  "implements",
];

function blankRange(source, ranges, start, end) {
  if (start === undefined || end === undefined || end <= start) {
    return;
  }
  ranges.push([start, end]);
}

function walk(node, ranges, source) {
  if (node === null || typeof node !== "object") {
    return;
  }
  if (Array.isArray(node)) {
    for (let i = 0; i < node.length; i++) {
      walk(node[i], ranges, source);
    }
    return;
  }
  const type = node.type;
  if (typeof type !== "string") {
    return;
  }
  if (type === "TSEnumDeclaration") {
    const error = new Error(
      "TypeScript enums are not supported by the runtime type stripper"
    );
    error.code = "ERR_TS_ENUM_UNSUPPORTED";
    throw error;
  }
  if (BLANK_NODES.has(type)) {
    blankRange(source, ranges, node.start, node.end);
    return;
  }
  if (node.importKind === "type" || node.exportKind === "type") {
    blankRange(source, ranges, node.start, node.end);
    return;
  }
  for (let i = 0; i < TYPE_FIELDS.length; i++) {
    const field = node[TYPE_FIELDS[i]];
    if (field === undefined || field === null) {
      continue;
    }
    const values = Array.isArray(field) ? field : [field];
    for (let j = 0; j < values.length; j++) {
      const entry = values[j];
      if (entry && typeof entry.start === "number") {
        blankRange(source, ranges, entry.start, entry.end);
      }
    }
  }
  if (type === "TSAsExpression" || type === "TSSatisfiesExpression") {
    blankRange(source, ranges, node.expression.end, node.end);
  } else if (type === "TSTypeAssertion") {
    blankRange(source, ranges, node.start, node.expression.start);
  } else if (type === "TSNonNullExpression") {
    blankRange(source, ranges, node.expression.end, node.end);
  } else if (type === "TSParameterProperty") {
    const error = new Error(
      "TypeScript parameter properties are not supported by the runtime type stripper"
    );
    error.code = "ERR_TS_PARAMETER_PROPERTY_UNSUPPORTED";
    throw error;
  }
  for (const key of Object.keys(node)) {
    if (key === "type" || key === "start" || key === "end" || key === "loc" ||
        key === "range") {
      continue;
    }
    if (TYPE_FIELDS.indexOf(key) !== -1) {
      continue;
    }
    walk(node[key], ranges, source);
  }
}

function stripTypes(source, filename) {
  let ast;
  try {
    ast = Parser.parse(source, {
      ecmaVersion: "latest",
      sourceType: "module",
      allowAwaitOutsideFunction: true,
    });
  } catch (error) {
    const wrapped = new SyntaxError(
      (filename || "<anonymous>") + ": " + error.message
    );
    wrapped.code = "ERR_TS_PARSE";
    throw wrapped;
  }
  const ranges = [];
  walk(ast, ranges, source);
  if (ranges.length === 0) {
    return source;
  }
  ranges.sort(function (left, right) {
    return left[0] - right[0];
  });
  let output = "";
  let position = 0;
  for (let i = 0; i < ranges.length; i++) {
    let start = ranges[i][0];
    let end = ranges[i][1];
    if (start < position) {
      start = position;
    }
    if (end <= start) {
      continue;
    }
    if (start > position) {
      output += source.slice(position, start);
    }
    for (let index = start; index < end; index++) {
      output += source[index] === "\n" ? "\n" : " ";
    }
    position = end;
  }
  output += source.slice(position);
  return output;
}

module.exports = { stripTypes: stripTypes };
