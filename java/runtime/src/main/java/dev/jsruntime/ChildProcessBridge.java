package dev.jsruntime;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.Arrays;

/**
 * Child process bridge: every process is created through
 * {@link Runtime#exec(String[], String[], File)} as required by the runtime
 * specification. Reads/blocks are performed by the caller (general thread
 * pool), so JavaScript stays non-blocking.
 */
public final class ChildProcessBridge {
    private final Process process;
    private final OutputStream stdin;
    private final InputStream stdout;
    private final InputStream stderr;

    public ChildProcessBridge(String[] command, String[] environment, String workingDirectory)
            throws IOException {
        Runtime runtime = Runtime.getRuntime();
        File directory = workingDirectory == null || workingDirectory.isEmpty()
                ? null
                : new File(workingDirectory);
        if (environment == null || environment.length == 0) {
            process = directory == null
                    ? runtime.exec(command)
                    : runtime.exec(command, null, directory);
        } else {
            process = runtime.exec(command, environment, directory);
        }
        stdin = process.getOutputStream();
        stdout = process.getInputStream();
        stderr = process.getErrorStream();
    }

    /** stream: 1 = stdout, 2 = stderr. Returns null at EOF. */
    public byte[] read(int stream, int maxBytes) throws IOException {
        InputStream input = stream == 1 ? stdout : stderr;
        byte[] buffer = new byte[Math.max(maxBytes, 1)];
        int read = input.read(buffer);
        if (read < 0) {
            return null;
        }
        return Arrays.copyOf(buffer, read);
    }

    public int writeStdin(byte[] data) throws IOException {
        stdin.write(data);
        stdin.flush();
        return data.length;
    }

    public void closeStdin() throws IOException {
        stdin.close();
    }

    public int waitFor() throws InterruptedException {
        return process.waitFor();
    }

    public int exitValue() {
        try {
            return process.exitValue();
        } catch (IllegalThreadStateException error) {
            return Integer.MIN_VALUE;
        }
    }

    public void kill() {
        process.destroyForcibly();
    }
}
