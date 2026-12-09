package dev.jsruntime;

import java.security.KeyFactory;
import java.security.KeyPair;
import java.security.KeyPairGenerator;
import java.security.PrivateKey;
import java.security.PublicKey;
import java.security.Signature;
import java.security.spec.ECGenParameterSpec;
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
