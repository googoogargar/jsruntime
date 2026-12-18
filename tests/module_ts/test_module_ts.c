/*
 * Module system: TypeScript type stripping (.ts) and wasm imports (.wasm).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "context.h"
#include "internal/module_system.h"
#include "jsrt/loop.h"
#include "quickjs.h"

static int failures;

static void check(bool condition, const char *what) {
  if (condition) {
    printf("ok - %s\n", what);
  } else {
    printf("not ok - %s\n", what);
    failures++;
  }
}

static void write_text(const char *path, const char *content) {
  FILE *file = fopen(path, "wb");
  if (file == NULL) {
    fprintf(stderr, "cannot create %s: %s\n", path, strerror(errno));
    exit(2);
  }
  fputs(content, file);
  fclose(file);
}

static void write_wasm(const char *path) {
  static const unsigned char bytes[] = {
      0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00, 0x01, 0x07, 0x01, 0x60,
      0x02, 0x7f, 0x7f, 0x01, 0x7f, 0x03, 0x02, 0x01, 0x00, 0x05, 0x03, 0x01,
      0x00, 0x01, 0x07, 0x10, 0x02, 0x03, 0x61, 0x64, 0x64, 0x00, 0x00, 0x06,
      0x6d, 0x65, 0x6d, 0x6f, 0x72, 0x79, 0x02, 0x00, 0x0a, 0x09, 0x01, 0x07,
      0x00, 0x20, 0x00, 0x20, 0x01, 0x6a, 0x0b};
  FILE *file = fopen(path, "wb");
  if (file == NULL) {
    fprintf(stderr, "cannot create %s: %s\n", path, strerror(errno));
    exit(2);
  }
  fwrite(bytes, 1, sizeof(bytes), file);
  fclose(file);
}

static const char *const typescript_source =
    "interface Point { x: number; y: number }\n"
    "type Numeric = number;\n"
    "function clamp(value: number, min: number, max: number): number {\n"
    "  return Math.min(Math.max(value, min), max);\n"
    "}\n"
    "const answer: number = 42 as number;\n"
    "function distance(a: Point, b: Point): number {\n"
    "  const dx: number = a.x - b.x;\n"
    "  const dy: number = a.y - b.y;\n"
    "  return Math.sqrt(dx * dx + dy * dy);\n"
    "}\n"
    "function identity<T>(value: T): T { return value; }\n"
    "module.exports = { answer, distance, identity };\n";

static const char *const esm_dep_source =
    "export const value = 40;\n"
    "export default 'dep-default';\n"
    "export function helper() { return 'helper'; }\n";

static const char *const esm_source =
    "import defaultExport, { value, helper as renamed } from './esm_dep.mjs';\n"
    "import { join } from 'node:path';\n"
    "export const sum = (a, b) => a + b + value;\n"
    "export default { name: 'main', joined: join('a', 'b'), dep: defaultExport, renamed: renamed() };\n"
    "export { sum as total };\n"
    "export * from './esm_dep.mjs';\n"
    "export async function dynamic() {\n"
    "  const dataModule = await import('data:text/javascript,export default 1');\n"
    "  globalThis.__dataImportValue = dataModule.default;\n"
    "  const loaded = await import('./esm_dep.mjs');\n"
    "  return loaded.value;\n"
    "}\n"
    "export const meta = typeof import.meta.url;\n"
    "export const metaDir = import.meta.dirname;\n"
    "export const resolvedDep = import.meta.resolve('./esm_dep.mjs');\n";

static const char *const package_json_source = "{ \"type\": \"module\" }\n";

static const char *const bare_import_source =
    "import pkg, { value } from 'bare-pkg';\n"
    "export const total = value + pkg.value;\n";

static const char *const cycle_a_source =
    "import { b } from './cyc_b.mjs';\n"
    "export const a = 'a';\n"
    "export function getB() { return b; }\n";

static const char *const cycle_b_source =
    "import { a } from './cyc_a.mjs';\n"
    "export const b = 'b';\n"
    "export function getA() { return a; }\n";

static const char *const cjs_import_source =
    "module.exports = { marker: 'cjs-helper' };\n";

static const char *const cjs_dynamic_source =
    "(async () => {\n"
    "  try {\n"
    "    const loaded = await import('./tla_dep.mjs');\n"
    "    globalThis.__cjsDynamic = loaded.value;\n"
    "  } catch (error) {\n"
    "    globalThis.__cjsDynamicError = String(error && error.message);\n"
    "  }\n"
    "})();\n";

static const char *const tla_dep_source =
    "export const value = await Promise.resolve(40);\n";

static const char *const tla_main_source =
    "import { value } from './tla_dep.mjs';\n"
    "export const total = value + 2;\n";

static const char *const pkg_module_source =
    "export const fromPackage = 'module';\n"
    "export const injector = new (class { get() { return `module.exports.default`; } })();\n"
    "export default 9;\n";

static const char *const cjs_module_source =
    "module.exports = { cjsValue: 7, label: 'cjs' };\n";

static const char *const interop_source =
    "import cjs, { cjsValue } from './cjs_mod.cjs';\n"
    "export const total = cjsValue + 1;\n"
    "export const same = cjs.cjsValue + ':' + cjs.label;\n";

static const char *const main_source =
    "const results = [];\n"
    "globalThis.__moduleResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const cycleNs = require('./cyc_a.mjs');\n"
    "check('relative require trailing slash', require('./scripts/') === 'DIR-INDEX' && require('./scripts') === 'FILE');\n"
    "check('esm cycle loads', cycleNs.a === 'a' && cycleNs.getB() === 'b' && require('./cyc_b.mjs').getA() === 'a');\n"
    "const cycleB = require('./cyc_b.mjs');\n"
    "check('esm cycle live bindings', cycleNs.getB() === 'b' && cycleB.getA() === 'a');\n"
    "require('./cjs_dynamic.js');\n"
    "setTimeout(() => { check('cjs dynamic import tla', globalThis.__cjsDynamic === 40 && globalThis.__cjsDynamicError === undefined); }, 100);\n"
    "const moduleBuiltin = require('node:module');\n"
    "const bufferModule = require('node:buffer');\n"
    "check('buffer File/Blob exports', typeof bufferModule.Blob === 'function' && typeof bufferModule.File === 'function' && typeof bufferModule.resolveObjectURL === 'function' && new bufferModule.File(['x'], 'f.txt').name === 'f.txt');\n"
    "check('module builtin exports', moduleBuiltin.isBuiltin('node:fs') === true && moduleBuiltin.builtinModules.indexOf('fs') !== -1 && require('module') === moduleBuiltin);\n"
    "check('module is Module function', typeof moduleBuiltin === 'function' && typeof moduleBuiltin.prototype === 'object' && typeof moduleBuiltin.prototype.require === 'function' && typeof moduleBuiltin._load === 'function' && typeof moduleBuiltin._resolveFilename === 'function' && moduleBuiltin.Module === moduleBuiltin);\n"
    "const compiledModule = new moduleBuiltin('compiled-probe');\n"
    "const compiledSource = 'module.exports = { answer: 42, dir: __dirname, base: require(\"node:path\").basename(__filename) };';\n"
    "compiledModule._compile(compiledSource, __dirname + '/compiled-probe.js');\n"
    "check('Module._compile', typeof compiledModule._compile === 'function' && compiledModule.exports.answer === 42 && compiledModule.exports.dir === __dirname && compiledModule.exports.base === 'compiled-probe.js');\n"
    "check('builtinModules format', moduleBuiltin.builtinModules.indexOf('fs/promises') !== -1 && moduleBuiltin.builtinModules.indexOf('node:fs') === -1);\n"
    "const strippedCode = moduleBuiltin.stripTypeScriptTypes('const value: number = 1;');\n"
    "check('stripTypeScriptTypes', strippedCode.indexOf(': number') === -1 && strippedCode.indexOf('const value') !== -1);\n"
    "const customRequire = moduleBuiltin.createRequire(__filename);\n"
    "const customMath = customRequire('./math.ts');\n"
    "check('createRequire', customMath.answer === 42 && customRequire.resolve('./math.ts').indexOf('math.ts') !== -1);\n"
    "const math = require('./math.ts');\n"
    "check('ts exports', math.answer === 42 && typeof math.distance === 'function');\n"
    "check('ts annotations/generics', math.distance({ x: 0, y: 0 }, { x: 3, y: 4 }) === 5 && math.identity('value') === 'value');\n"
    "const wasm = require('./addon.wasm');\n"
    "check('wasm exports', typeof wasm.add === 'function' && wasm.add(2, 3) === 5);\n"
    "const memory = wasm.memory;\n"
    "check('wasm memory', memory !== undefined && memory.byteLength === 65536);\n"
    "const esm = require('./esm.mjs');\n"
    "check('esm imports/exports', esm.sum(1, 1) === 42 && esm.total(1, 1) === 42);\n"
    "check('esm default export', esm.default.name === 'main' && esm.default.joined === 'a/b' && esm.default.dep === 'dep-default' && esm.default.renamed === 'helper');\n"
    "check('esm re-exports', esm.value === 40 && esm.helper() === 'helper');\n"
    "check('esm import.meta', esm.meta === 'string');\n"
    "check('import.meta.dirname', typeof esm.metaDir === 'string' && esm.metaDir.length > 0);\n"
    "check('import.meta.resolve', typeof esm.resolvedDep === 'string' && esm.resolvedDep.indexOf('file://') === 0 && esm.resolvedDep.indexOf('esm_dep.mjs') !== -1);\n"
    "const pkg = require('./esm_pkg/pkg.js');\n"
    "check('package type=module', pkg.fromPackage === 'module' && pkg.default === 9);\n"
    "check('package ESM with CJS-shaped string', pkg.injector.get() === 'module.exports.default' && typeof pkg.fromPackage === 'string');\n"
    "const bareEsm = require('./bare_import.mjs');\n"
    "check('esm bare package import', bareEsm.total === 14);\n"
    "const importedInternal = require('#internal');\n"
    "const importedWild = require('#wild/thing');\n"
    "check('package imports map', importedInternal.internal === true && importedWild.wild === true);\n"
    "let importsBlocked = null;\n"
    "try { require('#missing'); } catch (error) { importsBlocked = error; }\n"
    "check('package imports blocks unknown specifier', importsBlocked !== null && importsBlocked.code === 'ERR_PACKAGE_IMPORT_NOT_DEFINED');\n"
    "const exportedMain = require('exported-pkg');\n"
    "const exportedFeature = require('exported-pkg/feature');\n"
    "const exportedWild = require('exported-pkg/wild/thing');\n"
    "check('package exports map', exportedMain.main === true && exportedFeature.feature === true && exportedWild.thing === true);\n"
    "let exportsBlocked = null;\n"
    "try { require('exported-pkg/private'); } catch (error) { exportsBlocked = error; }\n"
    "check('package exports blocks unknown subpath', exportsBlocked !== null && exportsBlocked.code === 'ERR_PACKAGE_PATH_NOT_EXPORTED');\n"
    "let tlaError = null;\n"
    "try { require('./tla_main.mjs'); } catch (error) { tlaError = error; }\n"
    "check('top-level await require error', tlaError !== null && tlaError.code === 'ERR_REQUIRE_ASYNC_MODULE');\n"
    "const interop = require('./interop.mjs');\n"
    "check('cjs to esm named interop', interop.total === 8 && interop.same === '7:cjs');\n"
    "(async () => {\n"
    "  try {\n"
    "    check('esm dynamic import', (await esm.dynamic()) === 40);\n"
    "    check('data: import', globalThis.__dataImportValue === 1);\n"
    "    const builtinNs = await import('node:path');\n"
    "    check('dynamic import node: builtin', typeof builtinNs.basename === 'function');\n"
    "    const bareBuiltinNs = await import('path');\n"
    "    check('dynamic import bare builtin', typeof bareBuiltinNs.join === 'function');\n"
    "    const bareReNs = await import('./esm_reexport.mjs');\n"
    "    check('dynamic import bare re-export', bareReNs.reValue === 41 && bareReNs.extra === 're');\n"
    "    const u8Stream = new (require('node:stream').Readable)({ read() {} });\n"
    "    u8Stream.push(new Uint8Array([49, 58, 34, 36]));\n"
    "    const u8Chunk = u8Stream.read();\n"
    "    check('Uint8Array chunk normalized to Buffer', Buffer.isBuffer(u8Chunk) && u8Chunk.toString('utf-8').slice(0, 2) === '1:');\n"
    "    const condPkg = await import('cond-pkg');\n"
    "    check('esm import condition', condPkg.default() === 'import');\n"    "    const cjsCond = require('cjs-cond-pkg/sub');\n"
    "    check('cjs exports require condition', cjsCond.from === 'require');\n"
    "    const linked = require('linked-pkg');\n"
    "    check('symlink realpath resolution', linked.from === 'real-dep');\n"

    "    const depNs = await import('./esm_dep.mjs');\n"
    "    check('dynamic import relative ESM', depNs.value === 40);\n"
    "    const fileNs = await import('file://' + require('node:path').join(__dirname, 'esm_dep.mjs'));\n"
    "    check('dynamic import file URL', fileNs.value === 40);\n"
    "    const seen = [];\n"
    "    require('node:module').registerHooks({\n"
    "      resolve(specifier, context, next) {\n"
    "        seen.push(specifier);\n"
    "        return specifier === 'virtual:issue2'\n"
    "          ? { source: 'export const marker = 42;', format: 'module' }\n"
    "          : next(specifier, context);\n"
    "      },\n"
    "    });\n"
    "    const virtualNs = await import('virtual:issue2');\n"
    "    check('dynamic import via resolve hook', virtualNs.marker === 42 && seen.indexOf('virtual:issue2') !== -1);\n"
    "    const requiredEsm = require('./esm_dep.mjs');\n"
    "    check('require cycle-free ESM', requiredEsm.value === 40);\n"
    "    const cjsImported = await import('./cjs_import.js');\n"
    "    check('dynamic import CJS', cjsImported.default.marker === 'cjs-helper');\n"
    "    const cjsRequired = require('node:module').createRequire(__filename)('./cjs_import.js');\n"
    "    check('createRequire CJS', cjsRequired.marker === 'cjs-helper');\n"
    "  } catch (error) {\n"
    "    results.push('not ok - esm dynamic crashed: ' + error.message);\n"
    "  } finally {\n"
    "    globalThis.__esmDone = true;\n"
    "  }\n"
    "})();\n";

int main(void) {
  char directory[] = "/tmp/jsrt-module-ts-XXXXXX";
  if (mkdtemp(directory) == NULL) {
    fprintf(stderr, "mkdtemp failed: %s\n", strerror(errno));
    return 2;
  }
  char main_path[4096];
  char ts_path[4096];
  char wasm_path[4096];
  snprintf(main_path, sizeof(main_path), "%s/main.js", directory);
  snprintf(ts_path, sizeof(ts_path), "%s/math.ts", directory);
  snprintf(wasm_path, sizeof(wasm_path), "%s/addon.wasm", directory);
  write_text(main_path, main_source);
  char tla_dep_path[4096];
  char tla_main_path[4096];
  snprintf(tla_dep_path, sizeof(tla_dep_path), "%s/tla_dep.mjs", directory);
  snprintf(tla_main_path, sizeof(tla_main_path), "%s/tla_main.mjs", directory);
  write_text(tla_dep_path, tla_dep_source);
  write_text(tla_main_path, tla_main_source);
  char cjs_dynamic_path[4096];
  char reexport_path[4096];
  char dep_dir[4096];
  char dep_pkg[4096];
  char dep_index[4096];
  snprintf(reexport_path, sizeof(reexport_path), "%s/esm_reexport.mjs", directory);
  char node_modules_dir[4096];
  snprintf(node_modules_dir, sizeof(node_modules_dir), "%s/node_modules", directory);
  mkdir(node_modules_dir, 0777);
  snprintf(dep_dir, sizeof(dep_dir), "%s/node_modules/esm-dep", directory);
  snprintf(dep_pkg, sizeof(dep_pkg), "%s/package.json", dep_dir);
  snprintf(dep_index, sizeof(dep_index), "%s/index.mjs", dep_dir);
  mkdir(dep_dir, 0777);
  write_text(dep_pkg, "{\"name\":\"esm-dep\",\"type\":\"module\",\"main\":\"index.mjs\"}\n");
  write_text(dep_index, "export const reValue = 41;\n");
  write_text(reexport_path, "export { reValue } from 'esm-dep';\nexport const extra = 're';\n");
  char cond_dir[4096];
  char cond_pkg[4096];
  char cond_import[4096];
  char cond_default[4096];
  char node_modules_dir2[4096];
  snprintf(node_modules_dir2, sizeof(node_modules_dir2), "%s/node_modules", directory);
  mkdir(node_modules_dir2, 0777);
  snprintf(cond_dir, sizeof(cond_dir), "%s/node_modules/cond-pkg", directory);
  mkdir(cond_dir, 0777);
  snprintf(cond_pkg, sizeof(cond_pkg), "%s/package.json", cond_dir);
  snprintf(cond_import, sizeof(cond_import), "%s/import.mjs", cond_dir);
  snprintf(cond_default, sizeof(cond_default), "%s/default.cjs", cond_dir);
  write_text(cond_pkg, "{\"name\":\"cond-pkg\",\"exports\":{\".\":{\"import\":\"./import.mjs\",\"default\":\"./default.cjs\"}}}\n");
  write_text(cond_import, "export default function fromImport() { return 'import'; }\n");
  write_text(cond_default, "module.exports = { __esModule: true, default: function fromDefault() { return 'default'; } };\n");
  char cjs_cond_dir[4096];
  char cjs_cond_pkg[4096];
  char cjs_cond_impl[4096];
  snprintf(cjs_cond_dir, sizeof(cjs_cond_dir), "%s/node_modules/cjs-cond-pkg", directory);
  snprintf(cjs_cond_pkg, sizeof(cjs_cond_pkg), "%s/package.json", cjs_cond_dir);
  snprintf(cjs_cond_impl, sizeof(cjs_cond_impl), "%s/sub.js", cjs_cond_dir);
  mkdir(cjs_cond_dir, 0755);
  write_text(cjs_cond_pkg, "{\"name\":\"cjs-cond-pkg\",\"exports\":{\"./sub\":{\"require\":\"./sub.js\",\"import\":\"./sub.mjs\"}}}\n");
  write_text(cjs_cond_impl, "module.exports = { from: 'require' };\n");
  char real_dir[4096];
  char real_pkg[4096];
  char real_impl[4096];
  char real_dep_dir[4096];
  char real_dep_file[4096];
  char link_path[4096];
  snprintf(real_dir, sizeof(real_dir), "%s/real", directory);
  snprintf(real_pkg, sizeof(real_pkg), "%s/node_modules/linked-pkg", real_dir);
  snprintf(real_impl, sizeof(real_impl), "%s/index.js", real_pkg);
  snprintf(real_dep_dir, sizeof(real_dep_dir), "%s/node_modules/real-dep", real_dir);
  snprintf(real_dep_file, sizeof(real_dep_file), "%s/index.js", real_dep_dir);
  snprintf(link_path, sizeof(link_path), "%s/node_modules/linked-pkg", directory);
  char real_modules[4096];
  snprintf(real_modules, sizeof(real_modules), "%s/node_modules", real_dir);
  mkdir(real_dir, 0755);
  mkdir(real_modules, 0755);
  mkdir(real_pkg, 0755);
  mkdir(real_dep_dir, 0755);
  write_text(real_impl, "module.exports = require('real-dep');\n");
  write_text(real_dep_file, "module.exports = { from: 'real-dep' };\n");
  unlink(link_path);
  symlink(real_pkg, link_path);
  char scripts_dir[4096];
  char scripts_file[4096];
  char scripts_index[4096];
  snprintf(scripts_dir, sizeof(scripts_dir), "%s/scripts", directory);
  mkdir(scripts_dir, 0777);
  snprintf(scripts_file, sizeof(scripts_file), "%s/scripts.js", directory);
  snprintf(scripts_index, sizeof(scripts_index), "%s/scripts/index.js", directory);
  write_text(scripts_file, "module.exports = 'FILE';\n");
  write_text(scripts_index, "module.exports = 'DIR-INDEX';\n");
  snprintf(cjs_dynamic_path, sizeof(cjs_dynamic_path), "%s/cjs_dynamic.js", directory);
  write_text(cjs_dynamic_path, cjs_dynamic_source);
  char cjs_import_path[4096];
  snprintf(cjs_import_path, sizeof(cjs_import_path), "%s/cjs_import.js", directory);
  write_text(cjs_import_path, cjs_import_source);
  char cyc_a_path[4096];
  char cyc_b_path[4096];
  snprintf(cyc_a_path, sizeof(cyc_a_path), "%s/cyc_a.mjs", directory);
  snprintf(cyc_b_path, sizeof(cyc_b_path), "%s/cyc_b.mjs", directory);
  write_text(cyc_a_path, cycle_a_source);
  write_text(cyc_b_path, cycle_b_source);
  char bare_import_path[4096];
  snprintf(bare_import_path, sizeof(bare_import_path), "%s/bare_import.mjs", directory);
  write_text(bare_import_path, bare_import_source);
  char bare_pkg_dir[4096];
  char bare_pkg_lib[4096];
  char bare_pkg_manifest[4096];
  snprintf(bare_pkg_dir, sizeof(bare_pkg_dir), "%s/node_modules/bare-pkg", directory);
  snprintf(bare_pkg_lib, sizeof(bare_pkg_lib), "%s/node_modules/bare-pkg/lib.js", directory);
  snprintf(bare_pkg_manifest, sizeof(bare_pkg_manifest), "%s/node_modules/bare-pkg/package.json", directory);
  char bare_modules_dir[4096];
  snprintf(bare_modules_dir, sizeof(bare_modules_dir), "%s/node_modules", directory);
  mkdir(bare_modules_dir, 0755);
  mkdir(bare_pkg_dir, 0755);
  write_text(bare_pkg_manifest, "{\"name\":\"bare-pkg\",\"main\":\"lib.js\"}");
  write_text(bare_pkg_lib, "module.exports = { value: 7 };\n");
  write_text(ts_path, typescript_source);
  char esm_path[4096];
  char esm_dep_path[4096];
  snprintf(esm_path, sizeof(esm_path), "%s/esm.mjs", directory);
  snprintf(esm_dep_path, sizeof(esm_dep_path), "%s/esm_dep.mjs", directory);
  write_text(esm_path, esm_source);
  write_text(esm_dep_path, esm_dep_source);
  char pkg_dir[4096];
  snprintf(pkg_dir, sizeof(pkg_dir), "%s/esm_pkg", directory);
  mkdir(pkg_dir, 0755);
  char pkg_json_path[4096];
  char pkg_module_path[4096];
  snprintf(pkg_json_path, sizeof(pkg_json_path), "%s/package.json", pkg_dir);
  snprintf(pkg_module_path, sizeof(pkg_module_path), "%s/pkg.js", pkg_dir);
  write_text(pkg_json_path, package_json_source);
  write_text(pkg_module_path, pkg_module_source);
  char cjs_path[4096];
  char interop_path[4096];
  snprintf(cjs_path, sizeof(cjs_path), "%s/cjs_mod.cjs", directory);
  snprintf(interop_path, sizeof(interop_path), "%s/interop.mjs", directory);
  write_text(cjs_path, cjs_module_source);
  write_text(interop_path, interop_source);
  write_wasm(wasm_path);

  char original_cwd[4096];
  if (getcwd(original_cwd, sizeof(original_cwd)) == NULL) {
    return 2;
  }
  if (chdir(directory) != 0) {
    return 2;
  }

  char root_package[4096];
  char imports_target[4096];
  char imports_dir[4096];
  char imports_wild[4096];
  snprintf(root_package, sizeof(root_package), "%s/package.json", directory);
  snprintf(imports_target, sizeof(imports_target), "%s/imports_target.js", directory);
  snprintf(imports_dir, sizeof(imports_dir), "%s/imports", directory);
  snprintf(imports_wild, sizeof(imports_wild), "%s/imports/thing.js", directory);
  write_text(root_package,
             "{\"imports\":{\"#internal\":\"./imports_target.js\","
             "\"#wild/*\":\"./imports/*.js\"}}");
  write_text(imports_target, "module.exports = { internal: true };\n");
  mkdir(imports_dir, 0755);
  write_text(imports_wild, "module.exports = { wild: true };\n");

  char modules_dir[4096];
  char exported_dir[4096];
  char exported_lib[4096];
  snprintf(modules_dir, sizeof(modules_dir), "%s/node_modules", directory);
  snprintf(exported_dir, sizeof(exported_dir), "%s/node_modules/exported-pkg", directory);
  snprintf(exported_lib, sizeof(exported_lib), "%s/node_modules/exported-pkg/lib", directory);
  mkdir(modules_dir, 0755);
  mkdir(exported_dir, 0755);
  mkdir(exported_lib, 0755);
  char exported_manifest[4096];
  char exported_main[4096];
  char exported_feature[4096];
  char exported_thing[4096];
  snprintf(exported_manifest, sizeof(exported_manifest), "%s/package.json", exported_dir);
  snprintf(exported_main, sizeof(exported_main), "%s/main.js", exported_lib);
  snprintf(exported_feature, sizeof(exported_feature), "%s/feature.js", exported_lib);
  snprintf(exported_thing, sizeof(exported_thing), "%s/thing.js", exported_lib);
  write_text(exported_manifest,
             "{\"name\":\"exported-pkg\",\"exports\":{"
             "\".\":{\"require\":\"./lib/main.js\"},"
             "\"./feature\":\"./lib/feature.js\","
             "\"./wild/*\":\"./lib/*.js\"}}");
  write_text(exported_main, "module.exports = { main: true };\n");
  write_text(exported_feature, "module.exports = { feature: true };\n");
  write_text(exported_thing, "module.exports = { thing: true };\n");

  jsrt_context_t *context = jsrt_context_new();
  check(context != NULL, "context created");
  if (context == NULL) {
    return 1;
  }
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "module test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }
  check(jsrt_context_run(context) == 0, "module test loop ran");
  JSValue esmDone = jsrt_context_eval_value(context, "done.js", "__esmDone");
  check(JS_ToBool(ctx, esmDone) == 1, "esm dynamic import completed");
  JS_FreeValue(ctx, esmDone);

  JSValue results = jsrt_context_eval_value(context, "results.js", "__moduleResults");
  check(JS_IsArray(ctx, results), "module results collected");
  if (JS_IsArray(ctx, results)) {
    uint32_t length = 0;
    JSValue length_value = JS_GetPropertyStr(ctx, results, "length");
    JS_ToUint32(ctx, &length, length_value);
    JS_FreeValue(ctx, length_value);
    for (uint32_t i = 0; i < length; i++) {
      JSValue item = JS_GetPropertyUint32(ctx, results, i);
      const char *text = JS_ToCString(ctx, item);
      if (text != NULL) {
        printf("%s\n", text);
        if (strncmp(text, "not ok", 6) == 0) {
          failures++;
        }
        JS_FreeCString(ctx, text);
      }
      JS_FreeValue(ctx, item);
    }
  }
  JS_FreeValue(ctx, results);
  jsrt_context_free(context);

  if (chdir(original_cwd) != 0) {
    fprintf(stderr, "cannot restore cwd\n");
  }
  char command[4200];
  snprintf(command, sizeof(command), "rm -rf '%s'", directory);
  if (system(command) != 0) {
    fprintf(stderr, "warning: could not remove %s\n", directory);
  }

  if (failures != 0) {
    fprintf(stderr, "%d check(s) failed\n", failures);
    return 1;
  }
  printf("all TS/wasm module tests passed\n");
  return 0;
}
