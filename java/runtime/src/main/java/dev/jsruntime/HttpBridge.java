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
            .connectTimeout(15, TimeUnit.SECONDS)
            .readTimeout(60, TimeUnit.SECONDS)
            .writeTimeout(60, TimeUnit.SECONDS)
            .build();

    private HttpBridge() {
    }

    public static void request(String method, String url, String[] names,
            String[] values, byte[] body, long token) {
        Request.Builder builder = new Request.Builder().url(url);
        if (names != null && values != null) {
            for (int i = 0; i < names.length && i < values.length; i++) {
                builder.addHeader(names[i], values[i]);
            }
        }
        RequestBody requestBody = null;
        if (body != null) {
            requestBody = RequestBody.create(body, OCTET_STREAM, 0, body.length);
        }
        builder.method(method, requestBody);
        final long callToken = token;
        CLIENT.newCall(builder.build()).enqueue(new Callback() {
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
                    nativeComplete(callToken, response.code(), response.message(),
                            headerNames.toArray(new String[0]),
                            headerValues.toArray(new String[0]), data);
                }
            }
        });
    }

    private static native void nativeComplete(long token, int status,
            String message, String[] names, String[] values, byte[] body);

    private static native void nativeError(long token, String message);
}
