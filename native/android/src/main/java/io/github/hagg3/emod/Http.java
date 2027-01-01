package io.github.hagg3.emod;

import android.util.Log;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.ConnectException;
import java.net.HttpURLConnection;
import java.net.SocketTimeoutException;
import java.net.URL;
import java.net.UnknownHostException;
import java.nio.charset.StandardCharsets;
import java.util.Locale;

import javax.net.ssl.SSLException;

/**
 * The engine's HTTP, over HttpURLConnection. One blocking call per request, on the engine's worker thread
 * (seam/NetAndroid_native.cpp), which hears about the reply through the three native methods. `request` is the
 * native side's handle, valid for that call only. No engine state here: bytes in, bytes out.
 */
final class Http {
    private static final String TAG = "emod";
    private static final int CONNECT_TIMEOUT_MS = 15000;
    private static final int READ_TIMEOUT_MS = 30000;   // of silence, not the whole transfer
    private static final int MAX_REDIRECTS = 20;

    private static native void nativeTotal(long request, long total);
    private static native boolean nativeData(long request, byte[] bytes, int count);
    private static native boolean nativeCancelled(long request);

    /** Ends a request with the sentence the player is shown. */
    private static final class Failed extends IOException {
        Failed(String why) {
            super(why);
        }
    }

    private Http() {}

    /**
     * GET, or with a content type a POST of the file at bodyPath. The strings are UTF-8 bytes: JNI's own strings can't
     * carry every address. Returns null once the whole body of a 2xx reply has been passed on, else why not.
     * status[0] is the reply's status, 0 if none arrived.
     */
    static String run(byte[] url, byte[] contentType, byte[] bodyPath, long request, int[] status) {
        try {
            transfer(new URL(text(url)), contentType == null ? null : text(contentType),
                    bodyPath == null ? null : new File(text(bodyPath)), request, status);
            return null;
        } catch (IOException | RuntimeException e) {
            if (nativeCancelled(request)) return "cancelled";
            if (e instanceof Failed) return e.getMessage();
            Log.w(TAG, "http: " + e);
            if (e instanceof UnknownHostException || e instanceof ConnectException) return "could not connect";
            if (e instanceof SocketTimeoutException) return "the server stopped answering";
            if (e instanceof SSLException) return "the secure connection failed";
            // Worded "Cleartext HTTP traffic to ..." or "CLEARTEXT communication to ...".
            if (String.valueOf(e.getMessage()).toLowerCase(Locale.ROOT).contains("cleartext")) {
                return "plain http is not allowed for this address";
            }
            return "the connection failed";
        }
    }

    private static String text(byte[] utf8) {
        return new String(utf8, StandardCharsets.UTF_8);
    }

    private static void transfer(URL url, String contentType, File body, long request, int[] status) throws IOException {
        for (int redirects = 0; ; redirects++) {
            stopIfCancelled(request);
            final HttpURLConnection c = (HttpURLConnection) url.openConnection();
            try {
                c.setConnectTimeout(CONNECT_TIMEOUT_MS);
                c.setReadTimeout(READ_TIMEOUT_MS);
                c.setInstanceFollowRedirects(false);   // Java's own following never goes from http to https
                c.setUseCaches(false);
                c.setRequestProperty("User-Agent", "Emod/2.1.1");
                // Otherwise Android asks for gzip and unpacks it itself, and the length for the progress bar is lost.
                c.setRequestProperty("Accept-Encoding", "identity");
                if (contentType != null) send(c, contentType, body, request);

                final int code = c.getResponseCode();
                if (code < 0) throw new Failed("not a web server's reply");
                status[0] = code;
                final String next = c.getHeaderField("Location");
                final boolean moved = code == 301 || code == 302 || code == 303 || code == 307 || code == 308;
                if (moved && next != null && redirects < MAX_REDIRECTS) {
                    url = new URL(url, next);
                    if (code <= 303) contentType = null;   // a POST goes on as a GET
                    status[0] = 0;
                    continue;
                }
                if (code < 200 || code >= 300) throw new Failed("HTTP " + code);
                receive(c, request);
                return;
            } finally {
                c.disconnect();
            }
        }
    }

    /** With a length set beforehand: never chunked, which the upload server has not been seen to accept. */
    private static void send(HttpURLConnection c, String contentType, File body, long request) throws IOException {
        if (!body.isFile()) throw new Failed("could not read the upload");
        c.setRequestMethod("POST");
        c.setDoOutput(true);
        c.setFixedLengthStreamingMode(body.length());
        c.setRequestProperty("Content-Type", contentType);
        try (InputStream in = new FileInputStream(body); OutputStream out = c.getOutputStream()) {
            final byte[] buffer = new byte[1 << 16];
            for (int n; (n = in.read(buffer)) > 0; ) {
                stopIfCancelled(request);
                out.write(buffer, 0, n);
            }
        }
    }

    private static void receive(HttpURLConnection c, long request) throws IOException {
        final long total = c.getContentLengthLong();
        if (total >= 0) nativeTotal(request, total);
        long got = 0;
        try (InputStream in = c.getInputStream()) {
            final byte[] buffer = new byte[1 << 16];
            for (int n; (n = in.read(buffer)) >= 0; ) {
                stopIfCancelled(request);
                if (!nativeData(request, buffer, n)) throw new Failed("could not write the download");
                got += n;
            }
        }
        if (total >= 0 && got != total) throw new Failed("the download was cut short");
    }

    private static void stopIfCancelled(long request) throws Failed {
        if (nativeCancelled(request)) throw new Failed("cancelled");
    }
}
