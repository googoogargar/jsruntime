package dev.jsruntime;

import java.io.IOException;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.SynchronousQueue;
import java.util.concurrent.ThreadPoolExecutor;
import java.util.concurrent.TimeUnit;

import okhttp3.Call;
import okhttp3.Callback;
import okhttp3.Dispatcher;
import okhttp3.Headers;
import okhttp3.MediaType;
import okhttp3.OkHttpClient;
import okhttp3.Request;
import okhttp3.RequestBody;
import okhttp3.Response;
import okhttp3.ResponseBody;

/**
 * OkHttp bridge used by the runtime's http/https client modules.
 *
 * The runtime calls {@link #request} with a native token; OkHttp executes the
 * call on its dispatcher and reports back through the native callbacks, which
 * post the result onto the event loop thread. Requests are fully buffered.
 */
public final class HttpBridge {
    private static final MediaType OCTET_STREAM =
            MediaType.Companion.parse("application/octet-stream");
    private static final Dispatcher DISPATCHER = new Dispatcher(new ThreadPoolExecutor(
            0, Integer.MAX_VALUE, 60, TimeUnit.SECONDS, new SynchronousQueue<Runnable>(),
            runnable -> {
                Thread thread = new Thread(runnable, "jsrt-okhttp");
                thread.setDaemon(true);
                return thread;
            }));
    private static final OkHttpClient CLIENT = new OkHttpClient.Builder()
            .dispatcher(DISPATCHER)
            .followRedirects(false)
            .followSslRedirects(false)
            .connectTimeout(15, TimeUnit.SECONDS)
            .readTimeout(60, TimeUnit.SECONDS)
            .writeTimeout(60, TimeUnit.SECONDS)
            .build();

    private HttpBridge() {
    }

    private static final OkHttpClient INSECURE_CLIENT = buildInsecureClient();

    private static OkHttpClient buildInsecureClient() {
        try {
            final javax.net.ssl.X509TrustManager trustAll =
                    new javax.net.ssl.X509TrustManager() {
                        @Override
                        public void checkClientTrusted(
                                java.security.cert.X509Certificate[] chain, String authType) {
                        }

                        @Override
                        public void checkServerTrusted(
                                java.security.cert.X509Certificate[] chain, String authType) {
                        }

                        @Override
                        public java.security.cert.X509Certificate[] getAcceptedIssuers() {
                            return new java.security.cert.X509Certificate[0];
                        }
                    };
            javax.net.ssl.SSLContext context = javax.net.ssl.SSLContext.getInstance("TLS");
            context.init(null, new javax.net.ssl.TrustManager[] { trustAll }, null);
            return CLIENT.newBuilder()
                    .sslSocketFactory(context.getSocketFactory(), trustAll)
                    .hostnameVerifier((hostname, session) -> true)
                    .build();
        } catch (Exception error) {
            return CLIENT;
        }
    }

    public static void request(String method, String url, String[] names,
            String[] values, byte[] body, long token) {
        requestWith(CLIENT, method, url, names, values, body, token);
    }

    public static void requestInsecure(String method, String url, String[] names,
            String[] values, byte[] body, long token) {
        requestWith(INSECURE_CLIENT, method, url, names, values, body, token);
    }

    private static void requestWith(OkHttpClient client, String method, String url,
            String[] names, String[] values, byte[] body, long token) {
        Request.Builder builder = new Request.Builder().url(url);
        if (names != null && values != null) {
            for (int i = 0; i < names.length && i < values.length; i++) {
                builder.addHeader(names[i], values[i]);
            }
        }
        RequestBody requestBody = null;
        if (body != null) {
            MediaType type = OCTET_STREAM;
            if (names != null && values != null) {
                for (int i = 0; i < names.length && i < values.length; i++) {
                    if ("content-type".equalsIgnoreCase(names[i])) {
                        MediaType parsed = MediaType.parse(values[i]);
                        if (parsed != null) {
                            type = parsed;
                        }
                        break;
                    }
                }
            }
            requestBody = RequestBody.create(body, type, 0, body.length);
        }
        builder.method(method, requestBody);
        final long callToken = token;
        client.newCall(builder.build()).enqueue(new Callback() {
            @Override
            public void onFailure(Call call, IOException error) {
                String message = error.getMessage() != null
                        ? error.getMessage()
                        : error.getClass().getSimpleName();
                nativeError(callToken, message);
            }

            @Override
            public void onResponse(Call call, Response response) throws IOException {
                try (ResponseBody responseBody = response.body()) {
                    byte[] data = responseBody != null ? responseBody.bytes() : new byte[0];
                    Headers headers = response.headers();
                    List<String> headerNames = new ArrayList<>();
                    List<String> headerValues = new ArrayList<>();
                    for (int i = 0; i < headers.size(); i++) {
                        headerNames.add(headers.name(i));
                        headerValues.add(headers.value(i));
                    }
                    Headers trailers = response.trailers();
                    List<String> trailerNames = new ArrayList<>();
                    List<String> trailerValues = new ArrayList<>();
                    for (int i = 0; i < trailers.size(); i++) {
                        trailerNames.add(trailers.name(i));
                        trailerValues.add(trailers.value(i));
                    }
                    nativeComplete(callToken, response.code(), response.message(),
                            headerNames.toArray(new String[0]),
                            headerValues.toArray(new String[0]), data,
                            trailerNames.toArray(new String[0]),
                            trailerValues.toArray(new String[0]));
                }
            }
        });
    }

    private static native void nativeComplete(long token, int status,
            String message, String[] names, String[] values, byte[] body,
            String[] trailerNames, String[] trailerValues);

    private static native void nativeError(long token, String message);
}
