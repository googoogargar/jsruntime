package dev.jsruntime;

import java.io.IOException;
import java.io.ByteArrayInputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.InetSocketAddress;
import java.net.SocketTimeoutException;
import java.security.KeyStore;
import java.security.MessageDigest;
import java.security.SecureRandom;
import java.security.cert.Certificate;
import java.security.cert.CertificateFactory;
import java.util.Base64;
import java.security.cert.X509Certificate;
import java.util.Arrays;
import java.util.Collections;

import javax.net.ssl.SNIHostName;
import javax.net.ssl.SSLContext;
import javax.net.ssl.SSLSession;
import javax.net.ssl.SSLParameters;
import javax.net.ssl.SSLSession;
import javax.net.ssl.SSLSocket;
import javax.net.ssl.TrustManager;
import javax.net.ssl.TrustManagerFactory;
import javax.net.ssl.X509TrustManager;

/**
 * TLS client sockets backed by the platform JSSE provider. No OpenSSL is
 * bundled with the runtime.
 */
public final class TlsBridge {
    private TlsBridge() {
    }

    public static SSLSocket connect(String host, int port, String serverName,
            boolean rejectUnauthorized, int timeoutMillis, String[] alpnProtocols,
            String[] caCertificates) throws Exception {
        SSLContext context;
        if (rejectUnauthorized && caCertificates != null && caCertificates.length > 0) {
            CertificateFactory factory = CertificateFactory.getInstance("X.509");
            KeyStore store = KeyStore.getInstance(KeyStore.getDefaultType());
            store.load(null, null);
            int index = 0;
            for (String pem : caCertificates) {
                StringBuilder body = new StringBuilder();
                for (String line : pem.split("\\R")) {
                    if (line.startsWith("-----")) {
                        continue;
                    }
                    body.append(line.trim());
                }
                java.security.cert.Certificate certificate = factory.generateCertificate(
                        new ByteArrayInputStream(Base64.getDecoder().decode(body.toString())));
                store.setCertificateEntry("ca-" + index++, certificate);
            }
            TrustManagerFactory managers = TrustManagerFactory.getInstance(
                    TrustManagerFactory.getDefaultAlgorithm());
            managers.init(store);
            context = SSLContext.getInstance("TLS");
            context.init(null, managers.getTrustManagers(), null);
        } else if (rejectUnauthorized) {
            context = SSLContext.getInstance("TLS");
            context.init(null, null, null);
        } else {
            TrustManager[] trustAll = new TrustManager[] { new X509TrustManager() {
                @Override
                public void checkClientTrusted(X509Certificate[] chain, String authType) {
                }

                @Override
                public void checkServerTrusted(X509Certificate[] chain, String authType) {
                }

                @Override
                public X509Certificate[] getAcceptedIssuers() {
                    return new X509Certificate[0];
                }
            } };
            context = SSLContext.getInstance("TLS");
            context.init(null, trustAll, new SecureRandom());
        }
        SSLSocket socket = (SSLSocket) context.getSocketFactory().createSocket();
        socket.connect(new InetSocketAddress(host, port),
                timeoutMillis > 0 ? timeoutMillis : 10000);
        SSLParameters parameters = socket.getSSLParameters();
        if (serverName != null && !serverName.isEmpty()) {
            parameters.setServerNames(
                    Collections.singletonList(new SNIHostName(serverName)));
        }
        if (alpnProtocols != null && alpnProtocols.length > 0) {
            try {
                parameters.setApplicationProtocols(alpnProtocols);
            } catch (Throwable ignored) {
                // Android API < 29 has no ALPN parameters; leave it disabled.
            }
        }
        socket.setSSLParameters(parameters);
        socket.startHandshake();
        // Reads are polled from the loop thread; a 1ms timeout keeps the poll
        // non-blocking while still surfacing data promptly.
        socket.setSoTimeout(1);
        return socket;
    }

    public static byte[] readAvailable(SSLSocket socket, int maxBytes) throws IOException {
        InputStream input = socket.getInputStream();
        int available = input.available();
        if (available > 0) {
            byte[] buffer = new byte[Math.min(available, Math.max(maxBytes, 1))];
            int read = input.read(buffer);
            return read <= 0 ? new byte[0] : Arrays.copyOf(buffer, read);
        }
        if (socket.isClosed() || socket.isInputShutdown()) {
            return null;
        }
        try {
            byte[] buffer = new byte[Math.max(maxBytes, 1)];
            int read = input.read(buffer, 0, Math.max(maxBytes, 1));
            if (read < 0) {
                return null;
            }
            return Arrays.copyOf(buffer, read);
        } catch (SocketTimeoutException timeout) {
            return new byte[0];
        }
    }

    public static int write(SSLSocket socket, byte[] data) throws IOException {
        OutputStream output = socket.getOutputStream();
        output.write(data);
        output.flush();
        return data.length;
    }

    public static String[] sessionInfo(SSLSocket socket) {
        SSLSession session = socket.getSession();
        return new String[] { session.getProtocol(), session.getCipherSuite() };
    }

    public static String alpnProtocol(SSLSocket socket) {
        try {
            String protocol = socket.getApplicationProtocol();
            return protocol == null ? "" : protocol;
        } catch (Throwable ignored) {
            // Android API < 29 has no getApplicationProtocol().
            return "";
        }
    }

    public static void close(SSLSocket socket) {
        try {
            socket.close();
        } catch (IOException ignored) {
            // closing is best effort
        }
    }

    /** subject, issuer, sha256 fingerprint, notBefore, notAfter, protocol. */
    public static String[] peerCertificate(SSLSocket socket) throws Exception {
        SSLSession session = socket.getSession();
        Certificate[] certificates = session.getPeerCertificates();
        X509Certificate certificate = (X509Certificate) certificates[0];
        MessageDigest digest = MessageDigest.getInstance("SHA-256");
        byte[] fingerprint = digest.digest(certificate.getEncoded());
        StringBuilder hex = new StringBuilder();
        StringBuilder compact = new StringBuilder();
        for (int i = 0; i < fingerprint.length; i++) {
            if (i > 0) {
                hex.append(':');
            }
            hex.append(String.format("%02X", fingerprint[i] & 0xff));
            compact.append(String.format("%02x", fingerprint[i] & 0xff));
        }
        return new String[] {
                certificate.getSubjectX500Principal().getName(),
                certificate.getIssuerX500Principal().getName(),
                hex.toString(),
                Long.toString(certificate.getNotBefore().getTime()),
                Long.toString(certificate.getNotAfter().getTime()),
                session.getProtocol(),
                certificate.getSerialNumber().toString(16).toUpperCase(),
                compact.toString()
        };
    }
}
