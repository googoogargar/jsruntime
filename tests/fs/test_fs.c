/*
 * node:fs tests: sync/async/promises APIs, dedicated I/O pool, encodings,
 * Stats/Dirent and error mapping.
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
    "globalThis.__fsResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const fs = require('node:fs');\n"
    "const { pathToFileURL } = require('node:url');\n"
    "check('exports', typeof fs.readFileSync === 'function' && typeof fs.promises.readFile === 'function' && typeof fs.Stats === 'function');\n"
    "check('readv/writev exports', typeof fs.readv === 'function' && typeof fs.writev === 'function' && typeof fs.promises.readv === 'function' && typeof fs.promises.writev === 'function');\n"
    "\n"
    "fs.writeFileSync('a.txt', 'hello');\n"
    "const rawBuffer = fs.readFileSync('a.txt');\n"
    "check('readFileSync returns a Buffer', Buffer.isBuffer(rawBuffer) && rawBuffer.toString() === 'hello');\n"
    "check('readFileSync encoding', fs.readFileSync('a.txt', 'utf8') === 'hello');\n"
    "fs.appendFileSync('a.txt', ' world', 'utf8');\n"
    "check('appendFileSync', fs.readFileSync('a.txt', { encoding: 'utf8' }) === 'hello world');\n"
    "const stats = fs.statSync('a.txt');\n"
    "check('statSync', stats.isFile() === true && stats.isDirectory() === false && stats.size === 11);\n"
    "check('futimes', typeof fs.futimes === 'function' && typeof fs.futimesSync === 'function' && typeof fs.constants.COPYFILE_FICLONE === 'number');\n"
    "check('Stats toStringTag', Object.prototype.toString.call(stats) === '[object Stats]');\n"
    "check('Stats dates', stats.mtime instanceof Date && stats.atime instanceof Date && stats.ctime instanceof Date && stats.birthtime instanceof Date && Math.abs(stats.mtime.getTime() - stats.mtimeMs) < 1);\n"
    "fs.writeFileSync('bytes.bin', Buffer.from([1, 2, 3]));\n"
    "check('binary write/read', Array.from(fs.readFileSync('bytes.bin')).join(',') === '1,2,3');\n"
    "check('Buffer path', fs.readFileSync(Buffer.from('bytes.bin')).length === 3);\n"
    "check('URL path', fs.readFileSync(pathToFileURL(process.cwd() + '/a.txt'), 'utf8') === 'hello world');\n"
    "\n"
    "fs.mkdirSync('dir/sub', { recursive: true });\n"
    "check('mkdirSync recursive', fs.statSync('dir/sub').isDirectory() === true);\n"
    "fs.writeFileSync('dir/sub/b.txt', 'b');\n"
    "check('readdirSync', fs.readdirSync('dir/sub').join(',') === 'b.txt');\n"
    "check('readdirSync withFileTypes', fs.readdirSync('dir', { withFileTypes: true })[0].isDirectory() === true);\n"
    "check('readdirSync buffer encoding', Buffer.isBuffer(fs.readdirSync('dir/sub', { encoding: 'buffer' })[0]));\n"
    "check('accessSync/existsSync', (fs.accessSync('a.txt'), fs.existsSync('a.txt') === true && fs.existsSync('missing.txt') === false));\n"
    "check('realpathSync', fs.realpathSync('a.txt').endsWith('a.txt'));\n"
    "fs.renameSync('a.txt', 'c.txt');\n"
    "check('renameSync', fs.existsSync('a.txt') === false && fs.readFileSync('c.txt', 'utf8') === 'hello world');\n"
    "fs.unlinkSync('c.txt');\n"
    "check('unlinkSync', fs.existsSync('c.txt') === false);\n"
    "let enoent = null;\n"
    "try { fs.readFileSync('missing.txt'); } catch (error) { enoent = error; }\n"
    "check('ENOENT error mapping', enoent !== null && enoent.code === 'ENOENT' && enoent.syscall === 'open' && enoent.path === 'missing.txt');\n"
    "let nestedMkdir = null;\n"
    "try { fs.mkdirSync('nested/deep/leaf'); } catch (error) { nestedMkdir = error; }\n"
    "check('mkdir without recursive fails', nestedMkdir !== null && nestedMkdir.code === 'ENOENT');\n"
    "check('constants', fs.constants.F_OK === 0 && fs.constants.R_OK === 4 && fs.constants.W_OK === 2);\n"
    "\n"
    "/* file descriptors, copyFile, chmod, truncate, mkdtemp */\n"
    "const writeFd = fs.openSync('fd.txt', 'w');\n"
    "check('openSync', typeof writeFd === 'number' && writeFd > 0);\n"
    "check('writeSync', fs.writeSync(writeFd, Buffer.from('hello')) === 5);\n"
    "fs.closeSync(writeFd);\n"
    "const readFd = fs.openSync('fd.txt', 'r');\n"
    "const readBuffer = Buffer.alloc(5);\n"
    "check('readSync', fs.readSync(readFd, readBuffer, 0, 5, 0) === 5 && readBuffer.toString() === 'hello');\n"
    "const fdStats = fs.fstatSync(readFd);\n"
    "check('fstatSync', fdStats.size === 5 && fdStats.isFile() === true);\n"
    "fs.closeSync(readFd);\n"
    "fs.copyFileSync('fd.txt', 'copy.txt');\n"
    "check('copyFileSync', fs.readFileSync('copy.txt', 'utf8') === 'hello');\n"
    "fs.chmodSync('copy.txt', 0o600);\n"
    "check('chmodSync', (fs.statSync('copy.txt').mode & 0o777) === 0o600);\n"
    "fs.truncateSync('copy.txt', 2);\n"
    "check('truncateSync', fs.readFileSync('copy.txt', 'utf8') === 'he');\n"
    "const tempDir = fs.mkdtempSync('tmp-');\n"
    "check('mkdtempSync', tempDir.indexOf('tmp-') === 0 && fs.statSync(tempDir).isDirectory() === true);\n"
    "\n"
    "const watchdog = setTimeout(() => { globalThis.__fsTimedOut = true; }, 5000);\n"
    "function callbackCall(fn, ...args) { return new Promise((resolve, reject) => { fn(...args, (error, value) => error ? reject(error) : resolve(value)); }); }\n"
    "(async () => {\n"
    "  try {\n"
    "    const readContent = await callbackCall(fs.readFile, 'dir/sub/b.txt', 'utf8');\n"
    "    check('async readFile callback', readContent === 'b');\n"
    "    let settleWrite = null;\n"
    "    const writeCompleted = new Promise((resolve, reject) => { settleWrite = (error) => error ? reject(error) : resolve(); });\n"
    "    const writeReturn = fs.writeFile('async.txt', 'data', (error) => settleWrite(error));\n"
    "    check('async writeFile returns undefined', writeReturn === undefined);\n"
    "    await writeCompleted;\n"
    "    check('promises.readFile', (await fs.promises.readFile('async.txt', 'utf8')) === 'data');\n"
    "    check('promises.stat', (await fs.promises.stat('async.txt')).size === 4);\n"
    "    const readdirEntries = await callbackCall(fs.readdir, 'dir', { withFileTypes: true });\n"
    "    check('async readdir withFileTypes', readdirEntries[0].isDirectory() === true);\n"
    "    await fs.promises.mkdir('promises/deep/dir', { recursive: true });\n"
    "    check('promises.mkdir recursive', (await fs.promises.stat('promises/deep/dir')).isDirectory() === true);\n"
    "    await callbackCall(fs.rename, 'async.txt', 'renamed.txt');\n"
    "    check('async rename', (await fs.promises.readFile('renamed.txt', 'utf8')) === 'data');\n"
    "    await callbackCall(fs.unlink, 'renamed.txt');\n"
    "    check('async unlink', fs.existsSync('renamed.txt') === false);\n"
    "    await fs.promises.access('dir/sub/b.txt', fs.constants.F_OK);\n"
    "    check('promises.access', true);\n"
    "    check('promises.realpath', (await fs.promises.realpath('dir/sub/b.txt')).endsWith('b.txt'));\n"
    "    let callbackError = null;\n"
    "    await new Promise((resolve) => fs.readFile('missing-async.txt', (error) => { callbackError = error; resolve(); }));\n"
    "    check('async error mapping', callbackError !== null && callbackError.code === 'ENOENT');\n"
    "    let uncaughtSeen = null;\n"
    "    const onUncaught = (error) => { uncaughtSeen = error.message; };\n"
    "    process.on('uncaughtException', onUncaught);\n"
    "    fs.stat('a.txt', () => { throw new Error('boom-from-callback'); });\n"
    "    await new Promise((resolve) => setTimeout(resolve, 20));\n"
    "    process.removeListener('uncaughtException', onUncaught);\n"
    "    check('async callback uncaughtException', uncaughtSeen === 'boom-from-callback');\n"
    "    const concurrent = await Promise.all(Array.from({ length: 10 }, () => fs.promises.readFile('dir/sub/b.txt', 'utf8')));\n"
    "    check('concurrent async reads use the pool', concurrent.every((value) => value === 'b'));\n"
    "    const asyncFd = await new Promise((resolve, reject) => fs.open('fd.txt', 'r', (error, fd) => error ? reject(error) : resolve(fd)));\n"
    "    const asyncBuffer = Buffer.alloc(5);\n"
    "    const asyncRead = await new Promise((resolve, reject) => fs.read(asyncFd, asyncBuffer, 0, 5, 0, (error, bytes) => error ? reject(error) : resolve(bytes)));\n"
    "    check('async open/read/close', asyncRead === 5 && asyncBuffer.toString() === 'hello');\n"
    "    await callbackCall(fs.close, asyncFd);\n"
    "    await callbackCall(fs.copyFile, 'fd.txt', 'copy2.txt');\n"
    "    check('async copyFile', fs.readFileSync('copy2.txt', 'utf8') === 'hello');\n"
    "    await callbackCall(fs.chmod, 'copy2.txt', 0o644);\n"
    "    await callbackCall(fs.truncate, 'copy2.txt', 1);\n"
    "    check('async truncate', fs.readFileSync('copy2.txt', 'utf8') === 'h');\n"
    "    const asyncTemp = await callbackCall(fs.mkdtemp, 'async-tmp-');\n"
    "    check('async mkdtemp', asyncTemp.indexOf('async-tmp-') === 0);\n"
    "    const cpSource = tempDir + '/cp-source';\n"
    "    fs.mkdirSync(cpSource + '/sub', { recursive: true });\n"
    "    fs.writeFileSync(cpSource + '/one.txt', 'one');\n"
    "    fs.writeFileSync(cpSource + '/sub/two.txt', 'two');\n"
    "    fs.cpSync(cpSource, tempDir + '/cp-sync', { recursive: true });\n"
    "    check('cpSync', fs.readFileSync(tempDir + '/cp-sync/one.txt', 'utf8') === 'one' && fs.readFileSync(tempDir + '/cp-sync/sub/two.txt', 'utf8') === 'two');\n"
    "    await fs.promises.cp(cpSource, tempDir + '/cp-async', { recursive: true });\n"
    "    check('promises.cp', fs.readFileSync(tempDir + '/cp-async/one.txt', 'utf8') === 'one' && fs.readFileSync(tempDir + '/cp-async/sub/two.txt', 'utf8') === 'two');\n"
    "    fs.writeFileSync(tempDir + '/lines.txt', 'alpha\\nbeta\\n');\n"
    "    const vectorHandle = await fs.promises.open(cpSource + '/one.txt', 'r');\n"
    "    const vectorBuffers = [Buffer.alloc(1), Buffer.alloc(2)];\n"
    "    const vectorRead = await vectorHandle.readv(vectorBuffers, 0);\n"
    "    check('FileHandle.readv', vectorRead.bytesRead === 3 && vectorBuffers[0].toString() === 'o' && vectorBuffers[1].toString() === 'ne');\n"
    "    const vectorWriteHandle = await fs.promises.open(tempDir + '/vectors.txt', 'w');\n"
    "    const vectorWrite = await vectorWriteHandle.writev([Buffer.from('ab'), Buffer.from('cd')], 0);\n"
    "    await vectorWriteHandle.close();\n"
    "    await vectorHandle.close();\n"
    "    check('FileHandle.writev', vectorWrite.bytesWritten === 4 && fs.readFileSync(tempDir + '/vectors.txt', 'utf8') === 'abcd');\n"
    "    const linesHandle = await fs.promises.open(tempDir + '/lines.txt', 'r');\n"
    "    const lines = [];\n"
    "    for await (const line of linesHandle.readLines()) { lines.push(line); }\n"
    "    check('FileHandle.readLines', lines.join(',') === 'alpha,beta');\n"
    "    await linesHandle.close();\n"
    "    const webHandle = await fs.promises.open(cpSource + '/one.txt', 'r');\n"
    "    let webStreamText = '';\n"
    "    for await (const chunk of webHandle.readableWebStream()) { webStreamText += Buffer.from(chunk).toString(); }\n"
    "    check('FileHandle.readableWebStream', webStreamText === 'one');\n"
    "    await webHandle.close();\n"
    "    fs.writeFileSync('watched-promises.txt', 'before');\n"
    "    fs.mkdirSync(tempDir + '/rm-tree/nested', { recursive: true });\n"
    "    fs.writeFileSync(tempDir + '/rm-tree/nested/a.txt', 'a');\n"
    "    fs.rmSync(tempDir + '/rm-tree', { recursive: true, force: true });\n"
    "    check('fs.rmSync', fs.existsSync(tempDir + '/rm-tree') === false);\n"
    "    fs.mkdirSync(tempDir + '/rm-async/nested', { recursive: true });\n"
    "    fs.writeFileSync(tempDir + '/rm-async/nested/b.txt', 'b');\n"
    "    await fs.promises.rm(tempDir + '/rm-async', { recursive: true, force: true });\n"
    "    fs.mkdirSync(tempDir + '/rmdir-empty');\n"
    "    fs.rmdirSync(tempDir + '/rmdir-empty');\n"
    "    fs.mkdirSync(tempDir + '/rmdir-async');\n"
    "    await fs.promises.rmdir(tempDir + '/rmdir-async');\n"
    "    fs.mkdirSync(tempDir + '/rmdir-recursive/nested', { recursive: true });\n"
    "    fs.writeFileSync(tempDir + '/rmdir-recursive/nested/x.txt', 'x');\n"
    "    fs.rmdirSync(tempDir + '/rmdir-recursive', { recursive: true });\n"
    "    check('fs.rmdir variants', fs.existsSync(tempDir + '/rmdir-empty') === false && fs.existsSync(tempDir + '/rmdir-async') === false && fs.existsSync(tempDir + '/rmdir-recursive') === false);\n"
    "    check('fs.promises.rm', fs.existsSync(tempDir + '/rm-async') === false);\n"
    "    const watchIterator = fs.promises.watch('watched-promises.txt');\n"
    "    const watchNext = watchIterator.next();\n"
    "    await new Promise((resolve) => setTimeout(resolve, 100));\n"
    "    fs.writeFileSync('watched-promises.txt', 'after');\n"
    "    const promisesWatchEvent = await Promise.race([watchNext, new Promise((resolve) => setTimeout(() => resolve(null), 3000))]);\n"
    "    await watchIterator.return();\n"

    "    check('promises.watch', promisesWatchEvent !== null && typeof promisesWatchEvent.value.eventType === 'string');\n"
    "    const devEntries = fs.readdirSync('/dev', { withFileTypes: true });\n"
    "    const nullEntry = devEntries.find((entry) => entry.name === 'null');\n"
    "    check('Dirent device types', nullEntry !== undefined && nullEntry.isCharacterDevice() === true);\n"
    "    const fsAbort = new AbortController();\n"
    "    fsAbort.abort();\n"
    "    let fsAbortError = null;\n"
    "    try { await fs.promises.readFile(cpSource + '/one.txt', { signal: fsAbort.signal }); } catch (error) { fsAbortError = error; }\n"
    "    check('fs promises signal', fsAbortError !== null && fsAbortError.name === 'AbortError');\n"
    "    const promiseGlobbed = [];\n"
    "    for await (const match of fs.promises.glob('*.txt', { cwd: cpSource })) { promiseGlobbed.push(match); }\n"
    "    check('fs.promises.glob', promiseGlobbed.length >= 1 && promiseGlobbed.every((entry) => entry.endsWith('.txt')));\n"
    "    const typedEntries = fs.readdirSync(cpSource, { withFileTypes: true });\n"
    "    const parentDirEntries = [];\n"
    "    for await (const entry of await fs.promises.opendir(cpSource)) { parentDirEntries.push(entry); break; }\n"
    "    check('Dirent parentPath', typedEntries.every((entry) => entry.parentPath === cpSource) && parentDirEntries[0].path === cpSource);\n"
    "    const recursiveNames = fs.readdirSync(cpSource, { recursive: true });\n"
    "    check('readdirSync recursive', recursiveNames.indexOf('one.txt') !== -1);\n"
    "    check('realpath.native', typeof fs.realpathSync.native === 'function' && typeof fs.realpath.native === 'function' && fs.realpathSync.native(cpSource) === fs.realpathSync(cpSource));\n"
    "    const disposableHandle = await fs.promises.open(cpSource + '/one.txt', 'r');\n"
    "    check('FileHandle asyncDispose', typeof disposableHandle[Symbol.asyncDispose] === 'function');\n"
    "    await disposableHandle[Symbol.asyncDispose]();\n"
    "    const disposableDir = await fs.promises.opendir(cpSource);\n"
    "    check('Dir asyncDispose', typeof disposableDir[Symbol.asyncDispose] === 'function');\n"
    "    await disposableDir[Symbol.asyncDispose]();\n"
    "    const openedBlob = await fs.openAsBlob(cpSource + '/one.txt');\n"
    "    check('openAsBlob', openedBlob.size === 3 && (await openedBlob.text()) === 'one');\n"
    "    const globMatches = fs.globSync('**/*.txt', { cwd: cpSource }).sort();\n"
    "    check('globSync', globMatches.join(',') === 'one.txt,sub/two.txt');\n"
    "    const globFiltered = fs.globSync('**/*.txt', { cwd: cpSource, exclude: 'sub/**' });\n"
    "    check('globSync exclude', globFiltered.length === 1 && globFiltered[0] === 'one.txt');\n"
    "    const globAsyncMatches = (await callbackCall(fs.glob, '**/*.txt', { cwd: cpSource })).sort();\n"
    "    check('async glob', globAsyncMatches.join(',') === 'one.txt,sub/two.txt');\n"
    "    const handle = await fs.promises.open('fd.txt', 'r');\n"
    "    const handleBuffer = Buffer.alloc(5);\n"
    "    const handleRead = await handle.read(handleBuffer, 0, 5, 0);\n"
    "    check('FileHandle.read', handleRead === 5 && handleBuffer.toString() === 'hello');\n"
    "    check('FileHandle.stat', (await handle.stat()).size === 5);\n"
    "    await handle.close();\n"
    "    const handleWrite = await fs.promises.open('fh.txt', 'w');\n"
    "    await handleWrite.write(Buffer.from('abc'));\n"
    "    await handleWrite.close();\n"
    "    check('FileHandle.write', fs.readFileSync('fh.txt', 'utf8') === 'abc');\n"
    "    const fsPromises = require('node:fs/promises');\n"
    "    check('fs/promises re-exports fs.promises', fsPromises === fs.promises);\n"
    "    check('fs/promises readFile', (await fsPromises.readFile('fd.txt', 'utf8')) === 'hello');\n"
    "    fs.writeFileSync('stream.txt', '0123456789');\n"
    "    const readChunks = [];\n"
    "    for await (const chunk of fs.createReadStream('stream.txt', { highWaterMark: 4 })) { readChunks.push(chunk); }\n"
    "    check('createReadStream', Buffer.concat(readChunks).toString() === '0123456789');\n"
    "    const writeStream = fs.createWriteStream('stream-out.txt');\n"
    "    await new Promise((resolve, reject) => { writeStream.on('error', reject); writeStream.end('abcdef', resolve); });\n"
    "    check('createWriteStream', fs.readFileSync('stream-out.txt', 'utf8') === 'abcdef');\n"
    "    fs.writeFileSync('watched.txt', 'initial');\n"
    "    const watcher = fs.watch('watched.txt');\n"
    "    const watched = new Promise((resolve) => { watcher.once('change', (type, name) => resolve({ type, name })); });\n"
    "    fs.writeFileSync('watched.txt', 'changed');\n"
    "    const watchEvent = await Promise.race([watched, new Promise((resolve) => setTimeout(() => resolve(null), 2000))]);\n"
    "    check('fs.watch change event', watchEvent !== null && watchEvent.type === 'change');\n"
    "    watcher.close();\n"
    "    const abortWatcherController = new AbortController();\n"
    "    const abortWatcher = fs.watch(cpSource, { signal: abortWatcherController.signal });\n"
    "    let abortWatcherError = null;\n"
    "    abortWatcher.on('error', (error) => { abortWatcherError = error; });\n"
    "    abortWatcherController.abort();\n"
    "    await new Promise((resolve) => setTimeout(resolve, 5));\n"
    "    check('fs.watch signal', abortWatcherError !== null && abortWatcherError.name === 'AbortError');\n"
    "    fs.writeFileSync('link-target.txt', 'linked-data');\n"
    "    fs.symlinkSync('link-target.txt', 'link-symlink');\n"
    "    check('symlink/readlink sync', fs.readlinkSync('link-symlink') === 'link-target.txt');\n"
    "    fs.linkSync('link-target.txt', 'link-hard.txt');\n"
    "    check('hard link', fs.readFileSync('link-hard.txt', 'utf8') === 'linked-data');\n"
    "    check('readlink buffer option', Buffer.isBuffer(fs.readlinkSync('link-symlink', { encoding: 'buffer' })));\n"
    "    fs.utimesSync('link-target.txt', 1000000000, 1000000000);\n"
    "    check('utimesSync', Math.round(fs.statSync('link-target.txt').mtimeMs / 1000) === 1000000000);\n"
    "    await fs.promises.utimes('link-target.txt', 1000000001, 1000000001);\n"
    "    check('promises.utimes', Math.round(fs.statSync('link-target.txt').mtimeMs / 1000) === 1000000001);\n"
    "    await fs.promises.symlink('link-target.txt', 'link-symlink-async');\n"
    "    check('promises.symlink/readlink', (await fs.promises.readlink('link-symlink-async')) === 'link-target.txt');\n"
    "    const metaFd = fs.openSync('link-target.txt', 'r+');\n"
    "    fs.fchmodSync(metaFd, 0o600);\n"
    "    fs.fchownSync(metaFd, -1, -1);\n"
    "    fs.ftruncateSync(metaFd, 3);\n"
    "    fs.closeSync(metaFd);\n"
    "    check('fchmod/fchown/ftruncate', fs.readFileSync('link-target.txt', 'utf8') === 'lin');\n"
    "    const fsStats = fs.statfsSync('.');\n"
    "    check('statfsSync', fsStats.bsize > 0 && fsStats.blocks > 0 && fsStats.files > 0);\n"
    "    const asyncFsStats = await fs.promises.statfs('.');\n"
    "    check('promises.statfs', asyncFsStats.bsize === fsStats.bsize);\n"
    "    fs.writeFileSync('watchfile.txt', 'a');\n"
    "    const watchFileChange = await new Promise((resolve, reject) => {\n"
    "      fs.watchFile('watchfile.txt', { interval: 20 }, (current, previous) => {\n"
    "        fs.unwatchFile('watchfile.txt');\n"
    "        resolve({ current, previous });\n"
    "      });\n"
    "      setTimeout(() => fs.writeFileSync('watchfile.txt', 'bb'), 60);\n"
    "      setTimeout(() => reject(new Error('watchFile timeout')), 2000);\n"
    "    });\n"
    "    check('fs.watchFile change', watchFileChange.current.size === 2 && watchFileChange.previous.size === 1);\n"
    "    fs.mkdirSync('watchrec', { recursive: true });\n"
    "    fs.mkdirSync('watchrec/sub', { recursive: true });\n"
    "    const recursiveWatcher = fs.watch('watchrec', { recursive: true });\n"
    "    const recursiveEvent = new Promise((resolve) => {\n"
    "      recursiveWatcher.on('change', (type, name) => {\n"
    "        if (name.indexOf('sub/file.txt') !== -1) { resolve(name); }\n"
    "      });\n"
    "    });\n"
    "    fs.writeFileSync('watchrec/sub/file.txt', 'x');\n"
    "    const recursiveName = await Promise.race([recursiveEvent, new Promise((resolve) => setTimeout(() => resolve(null), 2000))]);\n"
    "    check('recursive fs.watch', recursiveName !== null && recursiveName.indexOf('sub/file.txt') !== -1);\n"
    "    recursiveWatcher.close();\n"
    "    const fileHandle = await fs.promises.open('filehandle.txt', 'w+');\n"
    "    await fileHandle.writeFile('hello world');\n"
    "    await fileHandle.truncate(5);\n"
    "    await fileHandle.chmod(0o600);\n"
    "    await fileHandle.utimes(new Date(2000000000000), new Date(2000000000000));\n"
    "    await fileHandle.sync();\n"
    "    await fileHandle.close();\n"
    "    const reader = await fs.promises.open('filehandle.txt', 'r');\n"
    "    const handleContent = await reader.readFile('utf8');\n"
    "    check('FileHandle readFile/truncate', handleContent === 'hello');\n"
    "    const handleStat = await reader.stat();\n"
    "    check('FileHandle metadata', handleStat.size === 5 && (handleStat.mode & 0o777) === 0o600 && Math.round(handleStat.mtimeMs / 1000) === 2000000000);\n"
    "    const handleChunks = [];\n"
    "    for await (const chunk of reader.createReadStream({ start: 0 })) {\n"
    "      handleChunks.push(chunk);\n"
    "    }\n"
    "    check('FileHandle createReadStream', Buffer.concat(handleChunks).toString() === 'hello');\n"
    "    const flowReader = await fs.promises.open('filehandle.txt', 'r');\n"
    "    const flowChunks = [];\n"
    "    const flowStream = flowReader.createReadStream({ start: 0 });\n"
    "    flowStream.on('data', (chunk) => flowChunks.push(chunk));\n"
    "    await new Promise((resolve, reject) => { flowStream.on('end', resolve); flowStream.on('error', reject); });\n"
    "    check('flowing read stream end', Buffer.concat(flowChunks).toString() === 'hello');\n"
    "    await flowReader.close();\n"
    "    await reader.close();\n"
    "    const syncDir = fs.opendirSync('.');\n"
    "    const firstEntry = syncDir.readSync();\n"
    "    check('opendirSync', firstEntry !== null && typeof firstEntry.name === 'string' && typeof firstEntry.isFile === 'function');\n"
    "    syncDir.closeSync();\n"
    "    const asyncDir = await fs.promises.opendir('.');\n"
    "    let dirEntries = 0;\n"
    "    for await (const entry of asyncDir) { if (entry !== null) { dirEntries++; } }\n"
    "    check('promises.opendir iteration', dirEntries > 0);\n"
    "    await asyncDir.close();\n"
    "    check('no watchdog timeout', globalThis.__fsTimedOut !== true);\n"
    "  } catch (error) {\n"
    "    results.push('not ok - fs async crashed: ' + error.message);\n"
    "    console.log(error.stack);\n"
    "  } finally {\n"
    "    clearTimeout(watchdog);\n"
    "    globalThis.__fsDone = true;\n"
    "  }\n"
    "})();\n";

int main(void) {
  char directory[] = "/tmp/jsrt-fs-XXXXXX";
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
    fprintf(stderr, "chdir failed: %s\n", strerror(errno));
    return 2;
  }

  jsrt_context_t *context = jsrt_context_new();
  check(context != NULL, "context created");
  if (context == NULL) {
    return 1;
  }
  check(!jsrt_module_is_builtin_loaded(context, "node:fs"), "fs starts unloaded");
  check(!jsrt_module_is_builtin_loaded(context, "node:fs/promises"),
        "fs/promises starts unloaded");
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "fs test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }
  check(jsrt_module_is_builtin_loaded(context, "node:fs"), "fs loaded on demand");

  check(jsrt_context_run(context) == 0, "fs test loop ran");
  check(jsrt_module_is_builtin_loaded(context, "node:fs/promises"),
        "fs/promises loaded on demand");
  JSValue done = jsrt_context_eval_value(context, "done.js", "__fsDone");
  check(JS_ToBool(ctx, done) == 1, "async fs work completed");
  JS_FreeValue(ctx, done);

  JSValue results = jsrt_context_eval_value(context, "results.js", "__fsResults");
  check(JS_IsArray(ctx, results), "fs results collected");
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
  printf("all fs tests passed\n");
  return 0;
}
