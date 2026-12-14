package dev.jsruntime;

import java.security.KeyFactory;
import java.security.KeyPair;
import java.security.KeyPairGenerator;
import java.security.PrivateKey;
import java.security.PublicKey;
import java.security.Signature;
import java.security.spec.ECGenParameterSpec;
import java.security.spec.ECParameterSpec;
import java.security.spec.ECPoint;
import java.security.spec.ECFieldFp;
import java.security.spec.ECPrivateKeySpec;
import java.security.spec.ECPublicKeySpec;
import java.security.spec.RSAPrivateCrtKeySpec;
import java.security.spec.RSAPublicKeySpec;
import java.math.BigInteger;
import java.security.AlgorithmParameters;
import java.security.interfaces.ECPrivateKey;
import java.security.interfaces.ECPublicKey;
import java.security.interfaces.RSAPrivateCrtKey;
import java.security.interfaces.RSAPublicKey;
import java.security.MessageDigest;
import java.security.spec.PKCS8EncodedKeySpec;
import java.security.spec.X509EncodedKeySpec;
import java.util.Base64;

import javax.crypto.Cipher;
import javax.crypto.spec.GCMParameterSpec;
import javax.crypto.spec.IvParameterSpec;
import javax.crypto.spec.SecretKeySpec;

/**
 * AES (CBC/GCM) and RSA signatures through java.security/JCE. No OpenSSL is
 * bundled with the runtime.
 */
public final class CryptoBridge {
    private CryptoBridge() {
    }

    public static Cipher cipherInit(byte[] key, byte[] iv, boolean encrypt,
            String transformation) throws Exception {
        java.security.Key secret = new javax.crypto.spec.SecretKeySpec(key, "AES");
        javax.crypto.Cipher cipher = javax.crypto.Cipher.getInstance(transformation);
        cipher.init(encrypt ? javax.crypto.Cipher.ENCRYPT_MODE
                            : javax.crypto.Cipher.DECRYPT_MODE,
                    secret, new javax.crypto.spec.IvParameterSpec(iv));
        return cipher;
    }

    public static Cipher cbcInit(byte[] key, byte[] iv, boolean encrypt) throws Exception {
        Cipher cipher = Cipher.getInstance("AES/CBC/PKCS5Padding");
        SecretKeySpec keySpec = new SecretKeySpec(key, "AES");
        if (iv != null && iv.length > 0) {
            cipher.init(encrypt ? Cipher.ENCRYPT_MODE : Cipher.DECRYPT_MODE, keySpec,
                    new IvParameterSpec(iv));
        } else {
            cipher.init(encrypt ? Cipher.ENCRYPT_MODE : Cipher.DECRYPT_MODE, keySpec);
        }
        return cipher;
    }

    public static byte[] cbcUpdate(Cipher cipher, byte[] data) throws Exception {
        return cipher.update(data);
    }

    public static byte[] cbcFinal(Cipher cipher, byte[] data) throws Exception {
        return cipher.doFinal(data);
    }

    public static byte[][] gcmEncrypt(byte[] key, byte[] iv, byte[] aad, byte[] data)
            throws Exception {
        Cipher cipher = Cipher.getInstance("AES/GCM/NoPadding");
        cipher.init(Cipher.ENCRYPT_MODE, new SecretKeySpec(key, "AES"),
                new GCMParameterSpec(128, iv));
        if (aad != null && aad.length > 0) {
            cipher.updateAAD(aad);
        }
        byte[] combined = cipher.doFinal(data);
        byte[] ciphertext = new byte[combined.length - 16];
        byte[] tag = new byte[16];
        System.arraycopy(combined, 0, ciphertext, 0, ciphertext.length);
        System.arraycopy(combined, ciphertext.length, tag, 0, 16);
        return new byte[][] { ciphertext, tag };
    }

    public static byte[] gcmDecrypt(byte[] key, byte[] iv, byte[] aad, byte[] ciphertext,
            byte[] tag) throws Exception {
        Cipher cipher = Cipher.getInstance("AES/GCM/NoPadding");
        cipher.init(Cipher.DECRYPT_MODE, new SecretKeySpec(key, "AES"),
                new GCMParameterSpec(128, iv));
        if (aad != null && aad.length > 0) {
            cipher.updateAAD(aad);
        }
        byte[] combined = new byte[ciphertext.length + tag.length];
        System.arraycopy(ciphertext, 0, combined, 0, ciphertext.length);
        System.arraycopy(tag, 0, combined, ciphertext.length, tag.length);
        return cipher.doFinal(combined);
    }

    private static byte[] encodeEcPoint(ECPublicKey key, ECParameterSpec spec) {
        int size = (spec.getCurve().getField().getFieldSize() + 7) / 8;
        byte[] out = new byte[1 + size * 2];
        out[0] = 0x04;
        byte[] x = key.getW().getAffineX().toByteArray();
        byte[] y = key.getW().getAffineY().toByteArray();
        System.arraycopy(x, Math.max(0, x.length - size), out, 1 + size - Math.min(size, x.length),
                Math.min(size, x.length));
        System.arraycopy(y, Math.max(0, y.length - size), out, 1 + size * 2 - Math.min(size, y.length),
                Math.min(size, y.length));
        return out;
    }

    public static String[] ecdhGenerate(String crv) throws Exception {
        ECParameterSpec spec = ecParameters(crv);
        KeyPairGenerator generator = KeyPairGenerator.getInstance("EC");
        generator.initialize(spec);
        KeyPair pair = generator.generateKeyPair();
        ECPrivateKey privateKey = (ECPrivateKey) pair.getPrivate();
        int size = (spec.getCurve().getField().getFieldSize() + 7) / 8;
        byte[] d = privateKey.getS().toByteArray();
        byte[] rawD = new byte[size];
        System.arraycopy(d, Math.max(0, d.length - size), rawD,
                size - Math.min(size, d.length), Math.min(size, d.length));
        return new String[] {
                pem("PRIVATE KEY", privateKey.getEncoded()),
                Base64.getEncoder().encodeToString(
                        encodeEcPoint((ECPublicKey) pair.getPublic(), spec)),
                Base64.getEncoder().encodeToString(rawD)
        };
    }


    /** Derive an ECDH key pair from a raw private scalar. */
    public static String[] ecdhFromPrivate(String crv, byte[] rawD) throws Exception {
        ECParameterSpec spec = ecParameters(crv);
        int size = (spec.getCurve().getField().getFieldSize() + 7) / 8;
        if (rawD.length != size) {
            throw new IllegalArgumentException("invalid private scalar length");
        }
        java.math.BigInteger d = new java.math.BigInteger(1, rawD);
        if (d.signum() == 0 || d.compareTo(spec.getOrder()) >= 0) {
            throw new IllegalArgumentException("invalid private scalar");
        }
        java.security.PrivateKey privateKey = java.security.KeyFactory.getInstance("EC")
                .generatePrivate(new java.security.spec.ECPrivateKeySpec(d, spec));
        ECPoint point = scalarMultiply(spec.getGenerator(), d, spec);
        java.security.PublicKey publicKey = java.security.KeyFactory.getInstance("EC")
                .generatePublic(new java.security.spec.ECPublicKeySpec(point, spec));
        byte[] encoded = encodeEcPoint((ECPublicKey) publicKey, spec);
        return new String[] {
                pem("PRIVATE KEY", privateKey.getEncoded()),
                Base64.getEncoder().encodeToString(encoded),
                Base64.getEncoder().encodeToString(rawD)
        };
    }

    private static ECPoint scalarMultiply(ECPoint point, java.math.BigInteger scalar,
            ECParameterSpec spec) {
        java.math.BigInteger modulus = ((java.security.spec.ECFieldFp) spec.getCurve().getField())
                .getP();
        java.math.BigInteger a = spec.getCurve().getA();
        ECPoint result = new ECPoint(java.math.BigInteger.ZERO, java.math.BigInteger.ZERO);
        ECPoint addend = point;
        java.math.BigInteger k = scalar;
        while (k.signum() != 0) {
            if (k.testBit(0)) {
                result = ecAdd(result, addend, a, modulus);
            }
            addend = ecAdd(addend, addend, a, modulus);
            k = k.shiftRight(1);
        }
        return result;
    }

    private static ECPoint ecAdd(ECPoint p, ECPoint q, java.math.BigInteger a,
            java.math.BigInteger modulus) {
        if (p.getAffineX().signum() == 0 && p.getAffineY().signum() == 0) {
            return q;
        }
        if (q.getAffineX().signum() == 0 && q.getAffineY().signum() == 0) {
            return p;
        }
        java.math.BigInteger slope;
        if (p.getAffineX().equals(q.getAffineX())) {
            if (p.getAffineY().equals(q.getAffineY())) {
                slope = p.getAffineY().multiply(java.math.BigInteger.valueOf(2))
                        .modInverse(modulus)
                        .multiply(p.getAffineX().multiply(p.getAffineX())
                                .multiply(java.math.BigInteger.valueOf(3)).add(a))
                        .mod(modulus);
            } else {
                return new ECPoint(java.math.BigInteger.ZERO, java.math.BigInteger.ZERO);
            }
        } else {
            slope = q.getAffineY().subtract(p.getAffineY()).mod(modulus)
                    .multiply(q.getAffineX().subtract(p.getAffineX()).mod(modulus)
                            .modInverse(modulus)).mod(modulus);
        }
        java.math.BigInteger x = slope.multiply(slope)
                .subtract(p.getAffineX()).subtract(q.getAffineX()).mod(modulus);
        java.math.BigInteger y = slope.multiply(p.getAffineX().subtract(x))
                .subtract(p.getAffineY()).mod(modulus);
        return new ECPoint(x, y);
    }


    /** Generate a finite-field Diffie-Hellman key pair. */
    public static String[] dhGenerate(int bits) throws Exception {
        java.security.KeyPairGenerator generator =
                java.security.KeyPairGenerator.getInstance("DH");
        generator.initialize(bits);
        java.security.KeyPair pair = generator.generateKeyPair();
        javax.crypto.interfaces.DHPrivateKey priv =
                (javax.crypto.interfaces.DHPrivateKey) pair.getPrivate();
        javax.crypto.interfaces.DHPublicKey pub =
                (javax.crypto.interfaces.DHPublicKey) pair.getPublic();
        return new String[] {
                Base64.getEncoder().encodeToString(
                        priv.getParams().getP().toByteArray()),
                Integer.toString(priv.getParams().getG().intValue()),
                Base64.getEncoder().encodeToString(priv.getX().toByteArray()),
                Base64.getEncoder().encodeToString(pub.getY().toByteArray())
        };
    }

    /** Compute a finite-field Diffie-Hellman shared secret. */
    public static byte[] dhCompute(byte[] privateKey, byte[] prime, byte[] generator,
            byte[] peerPublic) throws Exception {
        java.math.BigInteger p = new java.math.BigInteger(1, prime);
        java.math.BigInteger g = new java.math.BigInteger(1, generator);
        java.math.BigInteger x = new java.math.BigInteger(1, privateKey);
        java.math.BigInteger y = new java.math.BigInteger(1, peerPublic);
        javax.crypto.spec.DHPrivateKeySpec privateSpec =
                new javax.crypto.spec.DHPrivateKeySpec(x, p, g);
        javax.crypto.spec.DHPublicKeySpec publicSpec =
                new javax.crypto.spec.DHPublicKeySpec(y, p, g);
        java.security.KeyFactory factory = java.security.KeyFactory.getInstance("DH");
        javax.crypto.KeyAgreement agreement = javax.crypto.KeyAgreement.getInstance("DH");
        agreement.init(factory.generatePrivate(privateSpec));
        agreement.doPhase(factory.generatePublic(publicSpec), true);
        return agreement.generateSecret();
    }

    public static byte[] ecdhCompute(String privateKeyPem, String peerPublicBase64)
            throws Exception {
        PrivateKey privateKey = readPrivateKey(privateKeyPem);
        ECPrivateKey ecPrivate = (ECPrivateKey) privateKey;
        ECParameterSpec spec = ecPrivate.getParams();
        int size = (spec.getCurve().getField().getFieldSize() + 7) / 8;
        byte[] raw = Base64.getDecoder().decode(peerPublicBase64);
        if (raw.length != 1 + size * 2 || raw[0] != 0x04) {
            throw new IllegalArgumentException("invalid peer EC public key");
        }
        byte[] x = new byte[size];
        byte[] y = new byte[size];
        System.arraycopy(raw, 1, x, 0, size);
        System.arraycopy(raw, 1 + size, y, 0, size);
        ECPoint point = new ECPoint(new BigInteger(1, x), new BigInteger(1, y));
        ECPublicKey publicKey = (ECPublicKey) KeyFactory.getInstance("EC")
                .generatePublic(new ECPublicKeySpec(point, spec));
        javax.crypto.KeyAgreement agreement = javax.crypto.KeyAgreement.getInstance("ECDH");
        agreement.init(privateKey);
        agreement.doPhase(publicKey, true);
        return agreement.generateSecret();
    }

    public static String[] x509Info(String pemText) throws Exception {
        byte[] der = pemBody(pemText);
        java.security.cert.X509Certificate certificate =
                (java.security.cert.X509Certificate) java.security.cert.CertificateFactory
                        .getInstance("X.509")
                        .generateCertificate(new java.io.ByteArrayInputStream(der));
        MessageDigest sha1 = MessageDigest.getInstance("SHA-1");
        MessageDigest sha256 = MessageDigest.getInstance("SHA-256");
        byte[] fingerprint1 = sha1.digest(der);
        byte[] fingerprint256 = sha256.digest(der);
        StringBuilder first = new StringBuilder();
        StringBuilder second = new StringBuilder();
        for (int i = 0; i < fingerprint1.length; i++) {
            if (i > 0) {
                first.append(':');
            }
            first.append(String.format("%02X", fingerprint1[i] & 0xff));
        }
        for (int i = 0; i < fingerprint256.length; i++) {
            second.append(String.format("%02x", fingerprint256[i] & 0xff));
        }
        String publicKeyPem = pem("PUBLIC KEY", certificate.getPublicKey().getEncoded());
        return new String[] {
                certificate.getSubjectX500Principal().getName(),
                certificate.getIssuerX500Principal().getName(),
                certificate.getNotBefore().toString(),
                certificate.getNotAfter().toString(),
                certificate.getSerialNumber().toString(16).toUpperCase(),
                first.toString(),
                second.toString(),
                java.util.Base64.getEncoder().encodeToString(der),
                publicKeyPem,
                certificate.getBasicConstraints() >= 0 ? "true" : "false",
                String.valueOf(certificate.getKeyUsage() == null
                        ? 0 : certificate.getKeyUsage()[0] ? 1 : 0),
                certificate.getSubjectAlternativeNames() == null
                        ? "" : certificate.getSubjectAlternativeNames().toString()
        };
    }

    public static byte[] generatePrime(int bits) {
        java.math.BigInteger prime = java.math.BigInteger.probablePrime(
                bits, new java.security.SecureRandom());
        return prime.toByteArray();
    }

    public static boolean checkPrime(byte[] candidate) {
        java.math.BigInteger value = new java.math.BigInteger(1, candidate);
        return value.isProbablePrime(64);
    }

    public static String[] generateEcKeyPair(String namedCurve) throws Exception {
        String curve;
        if ("P-256".equalsIgnoreCase(namedCurve) || "prime256v1".equalsIgnoreCase(namedCurve)) {
            curve = "secp256r1";
        } else if ("P-384".equalsIgnoreCase(namedCurve)) {
            curve = "secp384r1";
        } else if ("P-521".equalsIgnoreCase(namedCurve)) {
            curve = "secp521r1";
        } else {
            curve = namedCurve;
        }
        KeyPairGenerator generator = KeyPairGenerator.getInstance("EC");
        generator.initialize(new ECGenParameterSpec(curve));
        KeyPair pair = generator.generateKeyPair();
        return new String[] {
                pem("PRIVATE KEY", pair.getPrivate().getEncoded()),
                pem("PUBLIC KEY", pair.getPublic().getEncoded())
        };
    }

    public static String[] generateRsaKeyPair(int bits) throws Exception {
        KeyPairGenerator generator = KeyPairGenerator.getInstance("RSA");
        generator.initialize(bits);
        KeyPair pair = generator.generateKeyPair();
        String privatePem = pem("PRIVATE KEY", pair.getPrivate().getEncoded());
        String publicPem = pem("PUBLIC KEY", pair.getPublic().getEncoded());
        return new String[] { privatePem, publicPem };
    }

    public static byte[] rsaPkcs1Encrypt(byte[] data, String publicKeyPem)
            throws Exception {
        PublicKey key = readPublicKey(publicKeyPem);
        javax.crypto.Cipher cipher =
                javax.crypto.Cipher.getInstance("RSA/ECB/PKCS1Padding");
        cipher.init(javax.crypto.Cipher.ENCRYPT_MODE, key);
        return cipher.doFinal(data);
    }

    public static byte[] rsaPkcs1Decrypt(byte[] data, String privateKeyPem)
            throws Exception {
        PrivateKey key = readPrivateKey(privateKeyPem);
        javax.crypto.Cipher cipher =
                javax.crypto.Cipher.getInstance("RSA/ECB/PKCS1Padding");
        cipher.init(javax.crypto.Cipher.DECRYPT_MODE, key);
        return cipher.doFinal(data);
    }

    public static byte[] rsaEncrypt(byte[] data, String publicKeyPem) throws Exception {
        PublicKey key = readPublicKey(publicKeyPem);
        Cipher cipher = Cipher.getInstance("RSA/ECB/OAEPWithSHA-256AndMGF1Padding");
        cipher.init(Cipher.ENCRYPT_MODE, key);
        return cipher.doFinal(data);
    }

    public static byte[] rsaDecrypt(byte[] data, String privateKeyPem) throws Exception {
        PrivateKey key = readPrivateKey(privateKeyPem);
        Cipher cipher = Cipher.getInstance("RSA/ECB/OAEPWithSHA-256AndMGF1Padding");
        cipher.init(Cipher.DECRYPT_MODE, key);
        return cipher.doFinal(data);
    }

    public static byte[] oaepEncrypt(String publicKeyPem, byte[] data, String hash,
            byte[] label) throws Exception {
        javax.crypto.Cipher cipher =
                javax.crypto.Cipher.getInstance("RSA/ECB/OAEPPadding");
        javax.crypto.spec.OAEPParameterSpec spec =
                new javax.crypto.spec.OAEPParameterSpec(
                        hash, "MGF1",
                        new java.security.spec.MGF1ParameterSpec(hash),
                        new javax.crypto.spec.PSource.PSpecified(label));
        cipher.init(javax.crypto.Cipher.ENCRYPT_MODE, readPublicKey(publicKeyPem), spec);
        return cipher.doFinal(data);
    }

    public static byte[] oaepDecrypt(String privateKeyPem, byte[] data, String hash,
            byte[] label) throws Exception {
        javax.crypto.Cipher cipher =
                javax.crypto.Cipher.getInstance("RSA/ECB/OAEPPadding");
        javax.crypto.spec.OAEPParameterSpec spec =
                new javax.crypto.spec.OAEPParameterSpec(
                        hash, "MGF1",
                        new java.security.spec.MGF1ParameterSpec(hash),
                        new javax.crypto.spec.PSource.PSpecified(label));
        cipher.init(javax.crypto.Cipher.DECRYPT_MODE, readPrivateKey(privateKeyPem), spec);
        return cipher.doFinal(data);
    }

    public static byte[] signPss(String privateKeyPem, byte[] data, String hash,
            int saltLength) throws Exception {
        PrivateKey key = readPrivateKey(privateKeyPem);
        java.security.Signature signature =
                java.security.Signature.getInstance("RSASSA-PSS");
        signature.setParameter(new java.security.spec.PSSParameterSpec(
                hash, "MGF1",
                new java.security.spec.MGF1ParameterSpec(hash), saltLength, 1));
        signature.initSign(key);
        signature.update(data);
        return signature.sign();
    }

    public static boolean verifyPss(String publicKeyPem, byte[] data,
            byte[] signatureBytes, String hash, int saltLength) throws Exception {
        PublicKey key = readPublicKey(publicKeyPem);
        java.security.Signature signature =
                java.security.Signature.getInstance("RSASSA-PSS");
        signature.setParameter(new java.security.spec.PSSParameterSpec(
                hash, "MGF1",
                new java.security.spec.MGF1ParameterSpec(hash), saltLength, 1));
        signature.initVerify(key);
        signature.update(data);
        return signature.verify(signatureBytes);
    }

    public static byte[] sign(String algorithm, byte[] data, String privateKeyPem)
            throws Exception {
        PrivateKey key = readPrivateKey(privateKeyPem);
        Signature signature = Signature.getInstance(signatureAlgorithm(algorithm, key));
        signature.initSign(key);
        signature.update(data);
        return signature.sign();
    }

    public static boolean verify(String algorithm, byte[] data, String publicKeyPem,
            byte[] signatureBytes) throws Exception {
        PublicKey key = readPublicKey(publicKeyPem);
        Signature signature = Signature.getInstance(signatureAlgorithm(algorithm, key));
        signature.initVerify(key);
        signature.update(data);
        return signature.verify(signatureBytes);
    }

    private static String signatureAlgorithm(String digest, java.security.Key key) {
        String upper = digest.replace("RSA-", "").toUpperCase();
        String family = key.getAlgorithm().equalsIgnoreCase("EC") ? "ECDSA" : "RSA";
        return upper + "with" + family;
    }

    private static String b64u(byte[] data) {
        return Base64.getUrlEncoder().withoutPadding().encodeToString(data);
    }

    private static String b64u(BigInteger value) {
        byte[] bytes = value.toByteArray();
        if (bytes.length > 1 && bytes[0] == 0) {
            byte[] trimmed = new byte[bytes.length - 1];
            System.arraycopy(bytes, 1, trimmed, 0, trimmed.length);
            bytes = trimmed;
        }
        return b64u(bytes);
    }

    private static String curveName(ECParameterSpec spec) {
        int size = spec.getCurve().getField().getFieldSize();
        if (size == 256) {
            return "P-256";
        }
        if (size == 384) {
            return "P-384";
        }
        return "P-521";
    }

    private static ECPoint addPoints(ECPoint a, ECPoint b, ECFieldFp field) {
        BigInteger p = field.getP();
        if (a.equals(ECPoint.POINT_INFINITY)) {
            return b;
        }
        if (b.equals(ECPoint.POINT_INFINITY)) {
            return a;
        }
        BigInteger x1 = a.getAffineX();
        BigInteger y1 = a.getAffineY();
        BigInteger x2 = b.getAffineX();
        BigInteger y2 = b.getAffineY();
        if (x1.equals(x2) && y1.add(y2).mod(p).signum() == 0) {
            return ECPoint.POINT_INFINITY;
        }
        BigInteger slope;
        if (x1.equals(x2) && y1.equals(y2)) {
            slope = x1.multiply(x1).multiply(BigInteger.valueOf(3))
                    .add(field.getP().subtract(BigInteger.valueOf(3)))
                    .multiply(y1.shiftLeft(1).modInverse(p)).mod(p);
        } else {
            slope = y2.subtract(y1).multiply(x2.subtract(x1).modInverse(p)).mod(p);
        }
        BigInteger x3 = slope.multiply(slope).subtract(x1).subtract(x2).mod(p);
        BigInteger y3 = slope.multiply(x1.subtract(x3)).subtract(y1).mod(p);
        return new ECPoint(x3, y3);
    }

    private static ECPoint multiplyPoint(ECPoint point, BigInteger scalar,
            ECFieldFp field, ECPoint infinity, ECPoint generator) {
        ECPoint result = ECPoint.POINT_INFINITY;
        for (int i = scalar.bitLength() - 1; i >= 0; i--) {
            result = addPoints(result, result, field);
            if (scalar.testBit(i)) {
                result = addPoints(result, point, field);
            }
        }
        return result;
    }

    public static String jwkExport(String pemText, boolean privateKey) throws Exception {
        java.security.Key key = privateKey ? readPrivateKey(pemText)
                : readPublicKey(pemText);
        if (key instanceof RSAPrivateCrtKey) {
            RSAPrivateCrtKey crt = (RSAPrivateCrtKey) key;
            return "{\"kty\":\"RSA\",\"n\":\"" + b64u(crt.getModulus())
                    + "\",\"e\":\"" + b64u(crt.getPublicExponent())
                    + "\",\"d\":\"" + b64u(crt.getPrivateExponent())
                    + "\",\"p\":\"" + b64u(crt.getPrimeP())
                    + "\",\"q\":\"" + b64u(crt.getPrimeQ())
                    + "\",\"dp\":\"" + b64u(crt.getPrimeExponentP())
                    + "\",\"dq\":\"" + b64u(crt.getPrimeExponentQ())
                    + "\",\"qi\":\"" + b64u(crt.getCrtCoefficient()) + "\"}";
        }
        if (key instanceof RSAPublicKey) {
            RSAPublicKey rsa = (RSAPublicKey) key;
            return "{\"kty\":\"RSA\",\"n\":\"" + b64u(rsa.getModulus())
                    + "\",\"e\":\"" + b64u(rsa.getPublicExponent()) + "\"}";
        }
        if (key instanceof ECPrivateKey) {
            ECPrivateKey ec = (ECPrivateKey) key;
            ECParameterSpec spec = ec.getParams();
            ECPoint publicPoint = multiplyPoint(spec.getGenerator(), ec.getS(),
                    (ECFieldFp) spec.getCurve().getField(), ECPoint.POINT_INFINITY,
                    spec.getGenerator());
            return "{\"kty\":\"EC\",\"crv\":\"" + curveName(spec)
                    + "\",\"x\":\"" + b64u(publicPoint.getAffineX())
                    + "\",\"y\":\"" + b64u(publicPoint.getAffineY())
                    + "\",\"d\":\"" + b64u(ec.getS()) + "\"}";
        }
        if (key instanceof ECPublicKey) {
            ECPublicKey ec = (ECPublicKey) key;
            return "{\"kty\":\"EC\",\"crv\":\"" + curveName(ec.getParams())
                    + "\",\"x\":\"" + b64u(ec.getW().getAffineX())
                    + "\",\"y\":\"" + b64u(ec.getW().getAffineY()) + "\"}";
        }
        throw new IllegalArgumentException("unsupported key type");
    }

    private static byte[] decodeJwk(String value) {
        return Base64.getUrlDecoder().decode(value);
    }

    private static BigInteger number(String value) {
        return new BigInteger(1, decodeJwk(value));
    }

    private static ECParameterSpec ecParameters(String crv) throws Exception {
        String curve = "P-256".equals(crv) ? "secp256r1"
                : "P-384".equals(crv) ? "secp384r1" : "secp521r1";
        AlgorithmParameters parameters = AlgorithmParameters.getInstance("EC");
        parameters.init(new ECGenParameterSpec(curve));
        return parameters.getParameterSpec(ECParameterSpec.class);
    }

    public static String jwkImport(String kty, String crv, String n, String e,
            String d, String p, String q, String dp, String dq, String qi,
            String x, String y, boolean privateKey) throws Exception {
        if ("RSA".equals(kty)) {
            if (privateKey) {
                RSAPrivateCrtKeySpec spec = new RSAPrivateCrtKeySpec(
                        number(n), number(e), number(d), number(p), number(q),
                        number(dp), number(dq), number(qi));
                return pem("PRIVATE KEY",
                        KeyFactory.getInstance("RSA").generatePrivate(spec).getEncoded());
            }
            RSAPublicKeySpec spec = new RSAPublicKeySpec(number(n), number(e));
            return pem("PUBLIC KEY",
                    KeyFactory.getInstance("RSA").generatePublic(spec).getEncoded());
        }
        if ("EC".equals(kty)) {
            ECParameterSpec parameters = ecParameters(crv);
            if (privateKey) {
                ECPrivateKeySpec spec = new ECPrivateKeySpec(number(d), parameters);
                return pem("PRIVATE KEY",
                        KeyFactory.getInstance("EC").generatePrivate(spec).getEncoded());
            }
            ECPoint point = new ECPoint(number(x), number(y));
            ECPublicKeySpec spec = new ECPublicKeySpec(point, parameters);
            return pem("PUBLIC KEY",
                    KeyFactory.getInstance("EC").generatePublic(spec).getEncoded());
        }
        throw new IllegalArgumentException("unsupported JWK kty");
    }

    private static String pem(String label, byte[] der) {
        String body = Base64.getMimeEncoder(64, new byte[] { '\n' }).encodeToString(der);
        return "-----BEGIN " + label + "-----\n" + body + "\n-----END " + label + "-----\n";
    }

    private static byte[] pemBody(String pem) {
        StringBuilder body = new StringBuilder();
        for (String line : pem.split("\\R")) {
            if (line.startsWith("-----")) {
                continue;
            }
            body.append(line.trim());
        }
        return Base64.getDecoder().decode(body.toString());
    }

    private static PrivateKey readPrivateKey(String pem) throws Exception {
        byte[] der = pemBody(pem);
        try {
            return KeyFactory.getInstance("RSA").generatePrivate(new PKCS8EncodedKeySpec(der));
        } catch (Exception rsaError) {
            return KeyFactory.getInstance("EC").generatePrivate(new PKCS8EncodedKeySpec(der));
        }
    }

    private static PublicKey readPublicKey(String pem) throws Exception {
        byte[] der = pemBody(pem);
        try {
            return KeyFactory.getInstance("RSA").generatePublic(new X509EncodedKeySpec(der));
        } catch (Exception rsaError) {
            return KeyFactory.getInstance("EC").generatePublic(new X509EncodedKeySpec(der));
        }
    }
}
