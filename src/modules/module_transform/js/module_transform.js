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


/* ------------------------------------------------------------------------- */
/* ESM -> CommonJS                                                           */
/* ------------------------------------------------------------------------- */

function collectPatternNames(pattern, names) {
  if (pattern === null || typeof pattern !== "object") {
    return;
  }
  switch (pattern.type) {
    case "Identifier":
      names.push(pattern.name);
      break;
    case "ObjectPattern":
      for (const property of pattern.properties) {
        if (property.type === "RestElement") {
          collectPatternNames(property.argument, names);
        } else {
          collectPatternNames(property.value, names);
        }
      }
      break;
    case "ArrayPattern":
      for (const element of pattern.elements) {
        if (element !== null) {
          collectPatternNames(element, names);
        }
      }
      break;
    case "AssignmentPattern":
      collectPatternNames(pattern.left, names);
      break;
    case "RestElement":
      collectPatternNames(pattern.argument, names);
      break;
    default:
      break;
  }
}

function esmToCjs(source, filename) {
  let ast;
  try {
    ast = Parser.parse(source, {
      ecmaVersion: "latest",
      sourceType: "module",
      allowAwaitOutsideFunction: true,
    });
  } catch (error) {
    const wrapped = new SyntaxError((filename || "<anonymous>") + ": " + error.message);
    wrapped.code = "ERR_ESM_PARSE";
    throw wrapped;
  }
  const edits = [];
  let importCounter = 0;
  const specifier = function (node) {
    return JSON.stringify(node.source.value);
  };

  for (const node of ast.body) {
    if (node.type === "ImportDeclaration") {
      const temp = "__import" + importCounter++;
      let code = "const " + temp + " = require(" + specifier(node) + ");\n";
      for (const item of node.specifiers) {
        if (item.type === "ImportDefaultSpecifier") {
          code +=
            "const " + item.local.name + " = (" + temp + " && " + temp +
            ".__esModule) ? " + temp + ".default : " + temp + ";\n";
        } else if (item.type === "ImportNamespaceSpecifier") {
          code += "const " + item.local.name + " = " + temp + ";\n";
        } else {
          const imported = item.imported.name !== undefined
            ? item.imported.name
            : item.imported.value;
          const binding = imported === item.local.name
            ? imported
            : imported + ": " + item.local.name;
          code += "const { " + binding + " } = " + temp + ";\n";
        }
      }
      edits.push({ start: node.start, end: node.end, text: code });
      continue;
    }
    if (node.type === "ExportNamedDeclaration") {
      if (node.declaration !== null) {
        edits.push({ start: node.start, end: node.declaration.start, text: "" });
        const names = [];
        if (node.declaration.type === "VariableDeclaration") {
          for (const declaration of node.declaration.declarations) {
            collectPatternNames(declaration.id, names);
          }
        } else if (node.declaration.id && node.declaration.id.name) {
          names.push(node.declaration.id.name);
        }
        let code = "";
        for (const name of names) {
          code += "exports." + name + " = " + name + ";\n";
        }
        if (code !== "") {
          edits.push({ start: node.end, end: node.end, text: "\n" + code });
        }
        continue;
      }
      let code = "";
      for (const item of node.specifiers) {
        const local = item.local.name !== undefined ? item.local.name : item.local.value;
        const exported = item.exported.name !== undefined
          ? item.exported.name
          : item.exported.value;
        if (node.source !== null) {
          code += "exports." + exported + " = require(" + specifier(node) + ")." +
            local + ";\n";
        } else {
          code += "exports." + exported + " = " + local + ";\n";
        }
      }
      edits.push({ start: node.start, end: node.end, text: code });
      continue;
    }
    if (node.type === "ExportDefaultDeclaration") {
      const declaration = node.declaration;
      if ((declaration.type === "FunctionDeclaration" ||
           declaration.type === "ClassDeclaration") && declaration.id) {
        edits.push({ start: node.start, end: declaration.start, text: "" });
        edits.push({
          start: node.end,
          end: node.end,
          text: "\nexports.default = " + declaration.id.name + ";\n",
        });
      } else {
        edits.push({ start: node.start, end: declaration.start, text: "exports.default = " });
      }
      continue;
    }
    if (node.type === "ExportAllDeclaration") {
      let code;
      if (node.exported !== null) {
        code = "exports." + node.exported.name + " = require(" + specifier(node) + ");\n";
      } else {
        const temp = "__exportStar" + importCounter++;
        code =
          "const " + temp + " = require(" + specifier(node) + ");\n" +
          "for (const key of Object.keys(" + temp + ")) {\n" +
          "  if (key !== 'default' && key !== '__esModule') { exports[key] = " +
          temp + "[key]; }\n" +
          "}\n";
      }
      edits.push({ start: node.start, end: node.end, text: code });
    }
  }

  // Dynamic import() and import.meta can appear anywhere.
  (function scan(node) {
    if (node === null || typeof node !== "object") {
      return;
    }
    if (Array.isArray(node)) {
      for (const item of node) {
        scan(item);
      }
      return;
    }
    const type = node.type;
    if (typeof type !== "string") {
      return;
    }
    if (type === "ImportExpression") {
      const argument = source.slice(node.source.start, node.source.end);
      edits.push({
        start: node.start,
        end: node.end,
        text: "Promise.resolve().then(function () { return require(" + argument + "); })",
      });
      return;
    }
    if (type === "MetaProperty" && node.meta && node.meta.name === "import") {
      edits.push({
        start: node.start,
        end: node.end,
        text: "({ url: 'file://' + __filename, filename: __filename })",
      });
      return;
    }
    for (const key of Object.keys(node)) {
      if (key === "type" || key === "start" || key === "end" || key === "loc" ||
          key === "range") {
        continue;
      }
      scan(node[key]);
    }
  })(ast);

  edits.sort(function (left, right) {
    return left.start - right.start || left.end - right.end;
  });
  let output = '"use strict";\nexports.__esModule = true;\n';
  let position = 0;
  for (const edit of edits) {
    if (edit.start < position) {
      continue;
    }
    output += source.slice(position, edit.start) + edit.text;
    position = edit.end;
  }
  output += source.slice(position);
  return output;
}

module.exports = { stripTypes: stripTypes, esmToCjs: esmToCjs };
