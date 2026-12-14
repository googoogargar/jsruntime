/*
 * node:readline and node:tty tests (observable behaviour, degraded TTY).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

static void write_file(const char *path, const char *content) {
  FILE *file = fopen(path, "wb");
  if (file == NULL) {
    fprintf(stderr, "cannot create %s: %s\n", path, strerror(errno));
    exit(2);
  }
  fputs(content, file);
  fclose(file);
}

static const char *const main_source =
    "const results = [];\n"
    "globalThis.__rlResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const { EventEmitter } = require('node:events');\n"
    "const readline = require('node:readline');\n"
    "const tty = require('node:tty');\n"
    "const dummyStream = new EventEmitter();\n"
    "dummyStream.write = () => true;\n"
    "const rlProbe = readline.createInterface({ input: dummyStream, output: dummyStream, terminal: false });\n"
    "check('readline getPrompt/write', typeof rlProbe.getPrompt === 'function' && typeof rlProbe.write === 'function' && rlProbe.getPrompt() === '> ' && rlProbe.write('x') === undefined);\n"
    "rlProbe.close();\n"
    "check('tty exports', typeof tty.isatty === 'function' && typeof tty.ReadStream === 'function' && typeof tty.WriteStream === 'function' && tty.Stream === tty.WriteStream);\n"
    "check('tty isatty is false on mobile', tty.isatty(0) === false);\n"
    "check('readline emitKeypressEvents', typeof readline.emitKeypressEvents === 'function');\n"
    "check('readline/promises', typeof require('node:readline/promises').createInterface === 'function' && typeof require('node:readline/promises').Interface === 'function');\n"
    "const readStream = new tty.ReadStream(0);\n"
    "check('tty ReadStream', readStream.isTTY === false && readStream.setRawMode(true) === readStream && readStream.isRaw() === true && readStream.isPaused() === false);\n"
    "const writeStream = new tty.WriteStream(1);\n"
    "check('tty WriteStream', writeStream.columns === 80 && writeStream.rows === 24 && writeStream.write('x') === true);\n"
    "check('tty window/colors', writeStream.getWindowSize().join('x') === '80x24' && writeStream.getColorDepth() === 1 && writeStream.hasColors() === false);\n"
    "function makeInput() {\n"
    "  const input = new EventEmitter();\n"
    "  input.pause = () => {};\n"
    "  input.resume = () => {};\n"
    "  input.setEncoding = () => {};\n"
    "  return input;\n"
    "}\n"
    "const controlOutput = { text: '', write(value) { this.text += value; return true; } };\n"
    "check('readline cursor controls', readline.cursorTo(controlOutput, 3, 2) === true && controlOutput.text.indexOf('\\u001b[3;4H') !== -1);\n"
    "controlOutput.text = '';\n"
    "readline.clearLine(controlOutput, 0);\n"
    "check('readline clearLine', controlOutput.text === '\\u001b[2K');\n"
    "controlOutput.text = '';\n"
    "readline.moveCursor(controlOutput, 1, -1);\n"
    "readline.clearScreenDown(controlOutput);\n"
    "check('readline move/clearScreen', controlOutput.text === '\\u001b[1A\\u001b[1C\\u001b[0J');\n"
    "const readlinePromises = require('node:readline/promises');\n"
    "const promisesInterface = readlinePromises.createInterface(makeInput(), { write: () => true });\n"
    "check('readline/promises exports', typeof readlinePromises.createInterface === 'function' && typeof promisesInterface.question === 'function' && promisesInterface.question('q') instanceof Promise);\n"
    "const questionAbort = new AbortController();\n"
    "const abortedQuestion = promisesInterface.question('q', { signal: questionAbort.signal });\n"
    "questionAbort.abort();\n"
    "(async () => {\n"
    "  let questionAbortError = null;\n"
    "  try { await abortedQuestion; } catch (error) { questionAbortError = error; }\n"
    "  check('question signal abort', questionAbortError !== null && questionAbortError.name === 'AbortError');\n"
    "})();\n"
    "promisesInterface.close();\n"
    "const input = makeInput();\n"
    "let outputText = '';\n"
    "const output = { write: (text) => { outputText += String(text); return true; } };\n"
    "const iface = readline.createInterface(input, output, false);\n"
    "const lines = [];\n"
    "iface.on('line', (line) => lines.push(line));\n"
    "input.emit('data', 'one\\ntwo\\r\\npartial');\n"
    "check('line splitting', lines.join(',') === 'one,two');\n"
    "input.emit('data', ' line\\n');\n"
    "check('partial line buffering', lines.join(',') === 'one,two,partial line');\n"
    "iface.question('question? ', () => {});\n"
    "check('question writes the prompt', outputText === 'question? ');\n"
    "check('pause/resume', iface.pause() === iface && iface.resume() === iface);\n"
    "const watchdog = setTimeout(() => { globalThis.__rlTimedOut = true; }, 5000);\n"
    "(async () => {\n"
    "  try {\n"
    "    const answer = await new Promise((resolve) => {\n"
    "      iface.question('name? ', resolve);\n"
    "      input.emit('data', 'Ada\\n');\n"
    "    });\n"
    "    check('question callback', answer === 'Ada');\n"
    "    const iterInput = makeInput();\n"
    "    const iterIface = readline.createInterface(iterInput, output, false);\n"
    "    const collected = [];\n"
    "    const iteration = (async () => { for await (const line of iterIface) { collected.push(line); } return collected; })();\n"
    "    iterInput.emit('data', 'a\\n');\n"
    "    setTimeout(() => iterIface.close(), 0);\n"
    "    check('async iterator', (await iteration).join(',') === 'a');\n"
    "    iface.close();\n"
    "    check('close', true);\n"
    "    check('no watchdog timeout', globalThis.__rlTimedOut !== true);\n"
    "  } catch (error) {\n"
    "    results.push('not ok - readline crashed: ' + error.message);\n"
    "  } finally {\n"
    "    clearTimeout(watchdog);\n"
    "    globalThis.__rlDone = true;\n"
    "  }\n"
    "})();\n";

int main(void) {
  char directory[] = "/tmp/jsrt-readline-XXXXXX";
  if (mkdtemp(directory) == NULL) {
    fprintf(stderr, "mkdtemp failed: %s\n", strerror(errno));
    return 2;
  }
  char main_path[4096];
  snprintf(main_path, sizeof(main_path), "%s/main.js", directory);
  write_file(main_path, main_source);

  char original_cwd[4096];
  if (getcwd(original_cwd, sizeof(original_cwd)) == NULL) {
    return 2;
  }
  if (chdir(directory) != 0) {
    return 2;
  }

  jsrt_context_t *context = jsrt_context_new();
  check(context != NULL, "context created");
  if (context == NULL) {
    return 1;
  }
  check(!jsrt_module_is_builtin_loaded(context, "node:readline"),
        "readline starts unloaded");
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "readline test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }
  check(jsrt_context_run(context) == 0, "readline test loop ran");
  JSValue done = jsrt_context_eval_value(context, "done.js", "__rlDone");
  check(JS_ToBool(ctx, done) == 1, "async readline work completed");
  JS_FreeValue(ctx, done);

  JSValue results = jsrt_context_eval_value(context, "results.js", "__rlResults");
  check(JS_IsArray(ctx, results), "readline results collected");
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
  printf("all readline/tty tests passed\n");
  return 0;
}
