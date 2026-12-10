package dev.jsruntime;

import java.io.ByteArrayInputStream;
import java.net.InetSocketAddress;
import java.security.KeyFactory;
import java.security.KeyStore;
import java.security.PrivateKey;
import java.security.cert.Certificate;
import java.security.cert.CertificateFactory;
import java.security.cert.X509Certificate;
import java.security.spec.PKCS8EncodedKeySpec;
import java.util.Base64;

import javax.net.ssl.KeyManagerFactory;
import javax.net.ssl.SSLContext;
import javax.net.ssl.SSLServerSocket;
import javax.net.ssl.SSLSocket;

/**
 * TLS server sockets backed by the platform JSSE provider. No OpenSSL is
 * bundled; certificates/keys are supplied as PEM strings.
 */
public final class TlsServerBridge {
    private final SSLServerSocket server;

    public TlsServerBridge(String certificatePem, String privateKeyPem, int port,
            String host, String[] protocols) throws Exception {
        CertificateFactory factory = CertificateFactory.getInstance("X.509");
        X509Certificate certificate = (X509Certificate) factory.generateCertificate(
                new ByteArrayInputStream(certificatePem.getBytes("UTF-8")));
        PrivateKey key = KeyFactory.getInstance("RSA")
                .generatePrivate(new PKCS8EncodedKeySpec(pemBody(privateKeyPem)));
        KeyStore store = KeyStore.getInstance("PKCS12");
        store.load(null, null);
        store.setKeyEntry("server", key, "changeit".toCharArray(),
                new Certificate[] { certificate });
        KeyManagerFactory managers = KeyManagerFactory
                .getInstance(KeyManagerFactory.getDefaultAlgorithm());
        managers.init(store, "changeit".toCharArray());
        SSLContext context = SSLContext.getInstance("TLS");
        context.init(managers.getKeyManagers(), null, null);
        server = (SSLServerSocket) context.getServerSocketFactory().createServerSocket();
        if (protocols != null && protocols.length > 0) {
            try {
                javax.net.ssl.SSLParameters parameters = server.getSSLParameters();
                parameters.setApplicationProtocols(protocols);
                server.setSSLParameters(parameters);
            } catch (Throwable ignored) {
                // Android API < 29 cannot advertise ALPN; keep HTTP/1.1.
            }
        }
        server.setReuseAddress(true);
        server.bind(new InetSocketAddress(
                host == null || host.isEmpty() ? "0.0.0.0" : host, port), 16);
    }

    public int port() {
        return server.getLocalPort();
    }

    public SSLSocket accept() throws Exception {
        SSLSocket socket = (SSLSocket) server.accept();
        socket.startHandshake();
        socket.setSoTimeout(1);
        return socket;
    }

    public void close() {
        try {
            server.close();
        } catch (Exception ignored) {
            // closing is best effort
        }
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
}
