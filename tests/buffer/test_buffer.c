/*
 * node:buffer tests: encodings, construction, allocation, views, comparison,
 * numeric accessors and iteration.
 */
#define _GNU_SOURCE
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "context.h"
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

int main(void) {
  jsrt_context_t *context = jsrt_context_new();
  check(context != NULL, "context created");
  if (context == NULL) {
    return 1;
  }
  JSContext *ctx = jsrt_context_js(context);

  const char *script =
      "globalThis.__bufferResults = [];\n"
      "const results = __bufferResults;\n"
      "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
      "const { Buffer, isUtf8 } = (() => { try { return require('node:buffer'); } catch (e) { return { Buffer: globalThis.Buffer }; } })();\n"
      "check('global Buffer exists', typeof Buffer === 'function');\n"
      "check('Buffer is a Uint8Array', Buffer.alloc(1) instanceof Uint8Array);\n"
      "check('Buffer.isBuffer', Buffer.isBuffer(Buffer.alloc(1)) && !Buffer.isBuffer(new Uint8Array(1)));\n"
      "check('utf8 roundtrip', Buffer.from('héllo 😀').toString('utf8') === 'héllo 😀');\n"
      "check('utf8 truncated replacement', Buffer.from([0xe0, 0xa4]).toString() === '\\ufffd');\n"
      "check('utf8 invalid subpart replacements', Buffer.from([0xe0, 0x80]).toString() === '\\ufffd\\ufffd');\n"
      "check('ascii', Buffer.from('abc', 'ascii').toString() === 'abc');\n"
      "check('ascii masks high bits', Buffer.from([0xc1]).toString('ascii') === 'A');\n"
      "check('latin1', Buffer.from([0xe9]).toString('latin1') === 'é');\n"
      "check('hex roundtrip', Buffer.from('deadbeef', 'hex').toString('hex') === 'deadbeef');\n"
      "check('base64', Buffer.from('hello').toString('base64') === 'aGVsbG8=');\n"
      "check('base64url', Buffer.from('hello').toString('base64url') === 'aGVsbG8');\n"
      "check('base64 decode', Buffer.from('aGVsbG8=', 'base64').toString() === 'hello');\n"
      "const utf16 = Buffer.from('hi', 'utf16le');\n"
      "check('utf16le bytes', utf16.length === 4 && utf16[0] === 104 && utf16[1] === 0 && utf16.toString('utf16le') === 'hi');\n"
      "check('byteLength', Buffer.byteLength('héllo') === 6);\n"
      "check('buffer constants', Buffer.constants.MAX_LENGTH > 0 && typeof Buffer.copyBytesFrom === 'function');\n"
      "const haystack = Buffer.from('ababab');\n"
      "check('lastIndexOf', haystack.lastIndexOf('ab') === 4 && haystack.lastIndexOf('ab', 3) === 2 && haystack.lastIndexOf('z') === -1);\n"
      "const aliasBuf = Buffer.alloc(1);\n"
      "check('uint8 aliases', aliasBuf.writeUint8(42, 0) === 1 && aliasBuf.readUint8(0) === 42);\n"
      "check('indexOf negative offset', haystack.indexOf('ab', -2) === 4);\n"
      "const u16 = Buffer.alloc(2);\n"
      "check('uint16 aliases', u16.writeUint16BE(513, 0) === 2 && u16.readUint16BE(0) === 513 && u16.readUint16LE(0) === 258);\n"
      "const bigU = Buffer.alloc(8);\n"
      "check('biguint aliases', bigU.writeBigUint64BE(42n, 0) === 8 && bigU.readBigUint64BE(0) === 42n);\n"
      "check('isEncoding', Buffer.isEncoding('utf8') === true && Buffer.isEncoding('BASE64URL') === true && Buffer.isEncoding('nope') === false && Buffer.isEncoding(1) === false);\n"
      "check('hex helpers', Buffer.fromHex('414243').toString() === 'ABC' && Buffer.from('ABC').toHex() === '414243');\n"
      "check('from array', Buffer.from([1, 2, 300]).equals(Buffer.from([1, 2, 44])));\n"
      "check('alloc default zero', Buffer.alloc(4).every((value) => value === 0));\n"
      "check('alloc fill string', Buffer.alloc(5, 'ab').toString() === 'ababa');\n"
      "check('allocUnsafe zeroed', Buffer.allocUnsafe(3).every((value) => value === 0));\n"
      "check('concat', Buffer.concat([Buffer.from('ab'), Buffer.from('cd')]).toString() === 'abcd');\n"
      "check('concat with totalLength', Buffer.concat([Buffer.from('ab'), Buffer.from('cd')], 3).toString() === 'abc');\n"
      "check('compare less', Buffer.compare(Buffer.from('abc'), Buffer.from('abd')) === -1);\n"
      "check('compare equal', Buffer.compare(Buffer.from('abc'), Buffer.from('abc')) === 0);\n"
      "check('compare greater', Buffer.compare(Buffer.from('abd'), Buffer.from('abc')) === 1);\n"
      "check('equals', Buffer.from('abc').equals(Buffer.from('abc')));\n"
      "check('indexOf', Buffer.from('hello world').indexOf('world') === 6);\n"
      "check('includes', Buffer.from('hello').includes('ell'));\n"
      "check('toJSON', JSON.stringify(Buffer.from([1, 2])) === '{\"type\":\"Buffer\",\"data\":[1,2]}');\n"
      "const source = Buffer.from('abcdef');\n"
      "const view = source.slice(1, 4);\n"
      "view[0] = 90;\n"
      "check('slice shares memory', source.toString() === 'aZcdef' && view.toString() === 'Zcd');\n"
      "const copyTarget = Buffer.alloc(3);\n"
      "Buffer.from('xyz').copy(copyTarget);\n"
      "check('copy', copyTarget.toString() === 'xyz');\n"
      "const fillTarget = Buffer.alloc(4);\n"
      "fillTarget.fill(65);\n"
      "check('fill number', fillTarget.toString() === 'AAAA');\n"
      "fillTarget.fill('ab');\n"
      "check('fill string', fillTarget.toString() === 'abab');\n"
      "const numeric = Buffer.alloc(24);\n"
      "numeric.writeUInt16LE(0x1234, 0);\n"
      "numeric.writeUInt16BE(0x1234, 2);\n"
      "numeric.writeInt32LE(-123456, 4);\n"
      "numeric.writeFloatBE(1.5, 8);\n"
      "numeric.writeDoubleLE(2.5, 16);\n"
      "check('numeric roundtrip', numeric.readDoubleLE(16) === 2.5 && numeric.readInt32LE(4) === -123456 && numeric.readFloatBE(8) === 1.5);\n"
      "const wide = Buffer.alloc(8);\n"
      "wide.writeUIntLE(0x123456, 0, 3);\n"
      "wide.writeUIntBE(0x123456, 3, 3);\n"
      "wide.writeIntLE(-2, 6, 2);\n"
      "check('read/write UIntLE/BE and IntLE', wide.readUIntLE(0, 3) === 0x123456 && wide.readUIntBE(3, 3) === 0x123456 && wide.readIntLE(6, 2) === -2);\n"
      "const bigNumeric = Buffer.alloc(8);\n"
      "bigNumeric.writeBigUInt64LE(12345678901234567890n, 0);\n"
      "check('BigUInt64LE roundtrip', bigNumeric.readBigUInt64LE(0) === 12345678901234567890n);\n"
      "bigNumeric.writeBigInt64BE(-2n, 0);\n"
      "check('BigInt64BE roundtrip', bigNumeric.readBigInt64BE(0) === -2n);\n"
      "const swapped = Buffer.from([1, 2, 3, 4]);\n"
      "swapped.swap16();\n"
      "check('swap16', swapped.join(',') === '2,1,4,3');\n"
      "const swapped32 = Buffer.from([1, 2, 3, 4, 5, 6, 7, 8]);\n"
      "swapped32.swap32();\n"
      "check('swap32', swapped32.join(',') === '4,3,2,1,8,7,6,5');\n"
      "const endian = Buffer.alloc(2);\n"
      "endian.writeUInt16LE(0x0102, 0);\n"
      "check('little endian bytes', endian[0] === 0x02 && endian[1] === 0x01);\n"
      "endian.writeUInt16BE(0x0102, 0);\n"
      "check('big endian bytes', endian[0] === 0x01 && endian[1] === 0x02);\n"
      "check('write returns bytes written', Buffer.alloc(5).write('abcd') === 4);\n"
      "check('keys/values/entries', Array.from(Buffer.from('ab').values()).join(',') === '97,98' && Array.from(Buffer.from('ab').entries())[1][0] === 1);\n"
      "const ab = new ArrayBuffer(4);\n"
      "const abView = new Uint8Array(ab);\n"
      "abView[0] = 7;\n"
      "const fromAb = Buffer.from(ab);\n"
      "check('from ArrayBuffer shares memory', fromAb[0] === 7);\n"
      "const original = Buffer.from('abc');\n"
      "const copied = Buffer.from(original);\n"
      "copied[0] = 122;\n"
      "check('from Buffer copies', original.toString() === 'abc' && copied.toString() === 'zbc');\n"
      "let encodingError = null;\n"
      "try { Buffer.from('x').toString('nope'); } catch (error) { encodingError = error; }\n"
      "check('unknown encoding throws', encodingError !== null && encodingError.code === 'ERR_UNKNOWN_ENCODING');\n"
      "let rangeError = null;\n"
      "try { Buffer.alloc(2).readUInt32LE(0); } catch (error) { rangeError = error; }\n"
      "check('out of range read throws', rangeError !== null && rangeError.code === 'ERR_OUT_OF_RANGE');\n"
      "check('Buffer.isAscii', Buffer.isAscii(Buffer.from('abc')) === true && Buffer.isAscii(Buffer.from([0x80])) === false);\n"
      "const sliceBuf = Buffer.from('hello');\n"
      "check('Buffer slices', sliceBuf.latin1Slice(0, 2) === 'he' && sliceBuf.utf8Slice(1, 3) === 'el' && sliceBuf.asciiSlice(0, 2) === 'he' && sliceBuf.hexSlice(0, 2) === '6865' && sliceBuf.base64Slice(0, 2) === 'aGU=');\n"
      "check('Buffer.isUtf8', Buffer.isUtf8(Buffer.from('h\u00e9')) === true && Buffer.isUtf8(Buffer.from([0xff])) === false);\n"
      "check('Buffer.atob/btoa', Buffer.btoa('hi') === 'aGk=' && Buffer.atob('aGk=') === 'hi');\n"
      "check('Buffer.constants', Buffer.constants.MAX_LENGTH > 0 && Buffer.constants.MAX_STRING_LENGTH > 0);\n"
      "const copySource = new Uint8Array([1, 2, 3, 4]);\n"
      "const copiedBytes = Buffer.copyBytesFrom(copySource, 1, 2);\n"
      "check('Buffer.copyBytesFrom', copiedBytes.length === 2 && copiedBytes[0] === 2 && copiedBytes[1] === 3);\n";

  check(jsrt_context_eval(context, "buffer-test.js", script) == 0, "buffer script evaluated");

  JSValue results = jsrt_context_eval_value(context, "results.js", "__bufferResults");
  check(JS_IsArray(ctx, results), "buffer results collected");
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

  check(jsrt_context_run(context) == 0, "loop runs cleanly");
  jsrt_context_free(context);

  if (failures != 0) {
    fprintf(stderr, "%d check(s) failed\n", failures);
    return 1;
  }
  printf("all buffer tests passed\n");
  return 0;
}
