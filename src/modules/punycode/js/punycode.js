// node:punycode — RFC 3492 punycode implementation (Node.js-compatible).
"use strict";

const maxInt = 2147483647;
const base = 36;
const tMin = 1;
const tMax = 26;
const skew = 38;
const damp = 700;
const initialBias = 72;
const initialN = 128;
const delimiter = "-";

function ucs2decode(string) {
  const output = [];
  let counter = 0;
  const length = string.length;
  while (counter < length) {
    const value = string.charCodeAt(counter++);
    if (value >= 0xd800 && value <= 0xdbff && counter < length) {
      const extra = string.charCodeAt(counter++);
      if ((extra & 0xfc00) === 0xdc00) {
        output.push(((value & 0x3ff) << 10) + (extra & 0x3ff) + 0x10000);
      } else {
        output.push(value);
        counter--;
      }
    } else {
      output.push(value);
    }
  }
  return output;
}

function ucs2encode(array) {
  let output = "";
  for (let i = 0; i < array.length; i++) {
    const value = array[i];
    if (value > 0xffff) {
      const adjusted = value - 0x10000;
      output += String.fromCharCode(
        0xd800 + (adjusted >> 10),
        0xdc00 + (adjusted & 0x3ff)
      );
    } else {
      output += String.fromCharCode(value);
    }
  }
  return output;
}

function adapt(delta, numPoints, firstTime) {
  let k = 0;
  delta = firstTime ? Math.floor(delta / damp) : delta >> 1;
  delta += Math.floor(delta / numPoints);
  for (; delta > ((base - tMin) * tMax) / 2; k += base) {
    delta = Math.floor(delta / (base - tMin));
  }
  return Math.floor(k + ((base - tMin + 1) * delta) / (delta + skew));
}

function digitToBasic(digit) {
  return digit + 22 + 75 * (digit < 26 ? 1 : 0);
}

function basicToDigit(codePoint) {
  if (codePoint >= 0x30 && codePoint <= 0x39) {
    return codePoint - 22;
  }
  if (codePoint >= 0x41 && codePoint <= 0x5a) {
    return codePoint - 0x41;
  }
  if (codePoint >= 0x61 && codePoint <= 0x7a) {
    return codePoint - 0x61;
  }
  return base;
}

function encode(input) {
  const output = [];
  const codePoints = ucs2decode(String(input));
  const inputLength = codePoints.length;
  let n = initialN;
  let delta = 0;
  let bias = initialBias;

  for (let i = 0; i < inputLength; i++) {
    if (codePoints[i] < 0x80) {
      output.push(String.fromCharCode(codePoints[i]));
    }
  }
  const basicLength = output.length;
  let handledCPCount = basicLength;
  if (basicLength > 0) {
    output.push(delimiter);
  }

  while (handledCPCount < inputLength) {
    let m = maxInt;
    for (let i = 0; i < inputLength; i++) {
      if (codePoints[i] >= n && codePoints[i] < m) {
        m = codePoints[i];
      }
    }
    delta += (m - n) * (handledCPCount + 1);
    if (delta > maxInt) {
      throw new RangeError("Overflow: input needs wider integers to process");
    }
    n = m;

    for (let i = 0; i < inputLength; i++) {
      const codePoint = codePoints[i];
      if (codePoint < n) {
        delta++;
        if (delta > maxInt) {
          throw new RangeError("Overflow: input needs wider integers to process");
        }
      }
      if (codePoint === n) {
        let q = delta;
        for (let k = base; ; k += base) {
          const t = k <= bias ? tMin : k >= bias + tMax ? tMax : k - bias;
          if (q < t) {
            break;
          }
          output.push(
            String.fromCharCode(digitToBasic(t + ((q - t) % (base - t))))
          );
          q = Math.floor((q - t) / (base - t));
        }
        output.push(String.fromCharCode(digitToBasic(q)));
        bias = adapt(delta, handledCPCount + 1, handledCPCount === basicLength);
        delta = 0;
        handledCPCount++;
      }
    }
    delta++;
    n++;
  }
  return output.join("");
}

function decode(input) {
  const output = [];
  const inputLength = String(input).length;
  let i = 0;
  let n = initialN;
  let bias = initialBias;
  let basic = String(input).lastIndexOf(delimiter);
  if (basic < 0) {
    basic = 0;
  }
  for (let j = 0; j < basic; j++) {
    const codePoint = String(input).charCodeAt(j);
    if (codePoint >= 0x80) {
      throw new RangeError("Illegal input >= 0x80 (not a basic code point)");
    }
    output.push(codePoint);
  }
  let index = basic > 0 ? basic + 1 : 0;
  while (index < inputLength) {
    const oldi = i;
    let w = 1;
    for (let k = base; ; k += base) {
      if (index >= inputLength) {
        throw new RangeError("Invalid input");
      }
      const digit = basicToDigit(String(input).charCodeAt(index++));
      if (digit >= base) {
        throw new RangeError("Invalid input");
      }
      if (digit > Math.floor((maxInt - i) / w)) {
        throw new RangeError("Overflow: input needs wider integers to process");
      }
      i += digit * w;
      const t = k <= bias ? tMin : k >= bias + tMax ? tMax : k - bias;
      if (digit < t) {
        break;
      }
      if (w > Math.floor(maxInt / (base - t))) {
        throw new RangeError("Overflow: input needs wider integers to process");
      }
      w *= base - t;
    }
    const out = output.length + 1;
    bias = adapt(i - oldi, out, oldi === 0);
    if (Math.floor(i / out) > maxInt - n) {
      throw new RangeError("Overflow: input needs wider integers to process");
    }
    n += Math.floor(i / out);
    i %= out;
    output.splice(i, 0, n);
    i++;
  }
  return ucs2encode(output);
}

function toASCII(input) {
  return String(input)
    .split(".")
    .map(function (label) {
      if (label.length === 0) {
        return label;
      }
      if (/^[\x00-\x7f]*$/.test(label)) {
        return label;
      }
      return "xn--" + encode(label);
    })
    .join(".");
}

function toUnicode(input) {
  return String(input)
    .split(".")
    .map(function (label) {
      if (label.length === 0) {
        return label;
      }
      if (!/^xn--/i.test(label)) {
        return label;
      }
      try {
        return decode(label.slice(4));
      } catch (error) {
        return label;
      }
    })
    .join(".");
}

module.exports = {
  version: "2.1.0",
  ucs2: { decode: ucs2decode, encode: ucs2encode },
  decode: decode,
  encode: encode,
  toASCII: toASCII,
  toUnicode: toUnicode,
};
