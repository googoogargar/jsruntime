package dev.jsruntime;

import java.io.IOException;
import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;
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
import okhttp3.WebSocket;
import okhttp3.WebSocketListener;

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
    private static final Map<Long, WebSocket> SOCKETS = new ConcurrentHashMap<>();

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


    /**
     * Open a WebSocket. Events are delivered through nativeWsEvent on the
     * token, marshalled onto the runtime's event loop by the native layer.
     */
    public static void webSocketOpen(String url, final long token) {
        Request request = new Request.Builder().url(url).build();
        WebSocket socket = CLIENT.newWebSocket(request, new WebSocketListener() {
            @Override
            public void onOpen(WebSocket webSocket, Response response) {
                nativeWsEvent(token, 0, response.message(), new byte[0], response.code());
            }

            @Override
            public void onMessage(WebSocket webSocket, String text) {
                nativeWsEvent(token, 1, text, new byte[0], 0);
            }

            @Override
            public void onMessage(WebSocket webSocket, okio.ByteString bytes) {
                nativeWsEvent(token, 2, "", bytes.toByteArray(), 0);
            }

            @Override
            public void onClosing(WebSocket webSocket, int code, String reason) {
                nativeWsEvent(token, 3, reason == null ? "" : reason, new byte[0], code);
            }

            @Override
            public void onClosed(WebSocket webSocket, int code, String reason) {
                SOCKETS.remove(token);
                nativeWsEvent(token, 4, reason == null ? "" : reason, new byte[0], code);
            }

            @Override
            public void onFailure(WebSocket webSocket, Throwable error, Response response) {
                SOCKETS.remove(token);
                String message = error.getMessage() == null
                        ? error.getClass().getSimpleName() : error.getMessage();
                nativeWsEvent(token, 5, message, new byte[0],
                        response == null ? 0 : response.code());
            }
        });
        SOCKETS.put(token, socket);
    }

    public static boolean webSocketSend(long token, String text) {
        WebSocket socket = SOCKETS.get(token);
        return socket != null && socket.send(text);
    }

    public static boolean webSocketSendBytes(long token, byte[] data) {
        WebSocket socket = SOCKETS.get(token);
        return socket != null && socket.send(okio.ByteString.of(data, 0, data.length));
    }

    public static void webSocketClose(long token, int code, String reason) {
        WebSocket socket = SOCKETS.get(token);
        if (socket != null) {
            socket.close(code, reason == null ? "" : reason);
        }
    }

    private static native void nativeWsEvent(long token, int type, String text,
            byte[] data, int code);


    /** Server-sent events client: streams SSE lines to the native layer. */
    public static void eventSourceOpen(String url, final long token) {
        Request request = new Request.Builder()
                .url(url)
                .header("Accept", "text/event-stream")
                .build();
        CLIENT.newCall(request).enqueue(new Callback() {
            @Override
            public void onFailure(Call call, IOException error) {
                String message = error.getMessage() == null
                        ? error.getClass().getSimpleName() : error.getMessage();
                nativeEventSourceEvent(token, 2, message, "", "", 0);
            }

            @Override
            public void onResponse(Call call, Response response) throws IOException {
                if (!response.isSuccessful() || response.body() == null) {
                    nativeEventSourceEvent(token, 2, "HTTP " + response.code(),
                            "", "", response.code());
                    response.close();
                    return;
                }
                nativeEventSourceEvent(token, 0, "", "", "", response.code());
                BufferedReader reader = new BufferedReader(
                        new InputStreamReader(response.body().byteStream(),
                                java.nio.charset.StandardCharsets.UTF_8));
                String data = "";
                String event = "";
                String id = "";
                int retry = 0;
                String line;
                try {
                    while ((line = reader.readLine()) != null) {
                        if (line.isEmpty()) {
                            if (!data.isEmpty()) {
                                nativeEventSourceEvent(token, 1, data, event, id, retry);
                            }
                            data = "";
                            event = "";
                            retry = 0;
                            continue;
                        }
                        if (line.startsWith(":")) {
                            continue;
                        }
                        int colon = line.indexOf(':');
                        String field = colon < 0 ? line : line.substring(0, colon);
                        String value = colon < 0 ? "" : line.substring(colon + 1);
                        if (value.startsWith(" ")) {
                            value = value.substring(1);
                        }
                        if (field.equals("data")) {
                            data += value + "\n";
                        } else if (field.equals("event")) {
                            event = value;
                        } else if (field.equals("id")) {
                            id = value;
                        } else if (field.equals("retry")) {
                            try {
                                retry = Integer.parseInt(value.trim());
                            } catch (NumberFormatException ignored) {
                                /* invalid retry is ignored */
                            }
                        }
                    }
                } finally {
                    reader.close();
                    response.close();
                }
            }
        });
    }

    public static void eventSourceClose(long token) {
        /* SSE streams are cancelled by dropping the registry entry in native code;
         * the HTTP call is closed when its stream reaches EOF. */
    }

    private static native void nativeEventSourceEvent(long token, int type,
            String data, String event, String id, int retry);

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
