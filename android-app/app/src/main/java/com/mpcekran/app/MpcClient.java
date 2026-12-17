package com.mpcekran.app;

import android.graphics.Bitmap;
import android.graphics.BitmapFactory;

import org.json.JSONObject;

import java.io.BufferedInputStream;
import java.io.ByteArrayOutputStream;
import java.io.EOFException;
import java.io.IOException;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Connects to MPC Ekran daemon over USB-C (default http://192.168.155.1:7420):
 *  - Decodes live multipart PNG frames on a dedicated reader thread.
 *  - Sends low-latency button, encoder, and CC control messages with CC coalescing.
 */
public final class MpcClient {

    public interface Callbacks {
        void onFrame(Bitmap bitmap);
        void onStatus(boolean connected, boolean hooked, int w, int h, int k1, int k2, int k3, int fader);
    }

    private final UsbNetworkHelper net;
    private final Callbacks callbacks;
    private final AtomicBoolean running = new AtomicBoolean(false);
    private final ExecutorService ctrlExec = Executors.newSingleThreadExecutor();
    private final ConcurrentHashMap<String, Integer> pendingCc = new ConcurrentHashMap<>();
    private final ConcurrentHashMap<String, Boolean> ccScheduled = new ConcurrentHashMap<>();

    private volatile String baseUrl = "http://192.168.155.1:7420";
    private Thread streamThread;
    private Thread statusThread;
    private volatile HttpURLConnection activeStreamConn;

    public MpcClient(UsbNetworkHelper net, Callbacks callbacks) {
        this.net = net;
        this.callbacks = callbacks;
    }

    public void setHost(String hostPort) {
        String clean = hostPort.trim();
        if (!clean.startsWith("http://") && !clean.startsWith("https://")) {
            clean = "http://" + clean;
        }
        while (clean.endsWith("/")) clean = clean.substring(0, clean.length() - 1);
        this.baseUrl = clean;
        reconnectNow();
    }

    public String getBaseUrl() {
        return baseUrl;
    }

    public void start() {
        if (!running.compareAndSet(false, true)) return;

        streamThread = new Thread(this::streamLoop, "mpc-stream");
        streamThread.setDaemon(true);
        streamThread.start();

        statusThread = new Thread(this::statusLoop, "mpc-status");
        statusThread.setDaemon(true);
        statusThread.start();
    }

    public void reconnectNow() {
        HttpURLConnection c = activeStreamConn;
        if (c != null) {
            try { c.disconnect(); } catch (Exception ignored) {}
        }
    }

    public void stop() {
        running.set(false);
        reconnectNow();
        ctrlExec.shutdownNow();
    }

    public void sendButton(String id, String state) {
        ctrlExec.execute(() -> fireGet("/api/btn?id=" + id + "&state=" + state));
    }

    public void sendEncoder(int delta) {
        if (delta == 0) return;
        ctrlExec.execute(() -> fireGet("/api/enc?delta=" + delta));
    }

    public void sendCc(String id, int value) {
        int clamped = Math.max(0, Math.min(127, value));
        pendingCc.put(id, clamped);
        if (ccScheduled.putIfAbsent(id, Boolean.TRUE) == null) {
            ctrlExec.execute(() -> {
                ccScheduled.remove(id);
                Integer v = pendingCc.remove(id);
                if (v != null) {
                    fireGet("/api/cc?id=" + id + "&val=" + v);
                }
            });
        }
    }

    private void fireGet(String path) {
        HttpURLConnection conn = null;
        try {
            conn = net.openConnection(baseUrl + path);
            conn.setConnectTimeout(1200);
            conn.setReadTimeout(1200);
            conn.setRequestMethod("GET");
            conn.setRequestProperty("Connection", "keep-alive");
            int code = conn.getResponseCode();
            InputStream is = (code >= 200 && code < 400) ? conn.getInputStream() : conn.getErrorStream();
            if (is != null) {
                byte[] skip = new byte[128];
                while (is.read(skip) > 0) {}
                is.close();
            }
        } catch (Exception ignored) {
        } finally {
            if (conn != null) conn.disconnect();
        }
    }

    private void statusLoop() {
        while (running.get()) {
            HttpURLConnection conn = null;
            try {
                conn = net.openConnection(baseUrl + "/api/status");
                conn.setConnectTimeout(1500);
                conn.setReadTimeout(1500);
                if (conn.getResponseCode() == 200) {
                    String json = readSmallStream(conn.getInputStream());
                    JSONObject obj = new JSONObject(json);
                    if (obj.optBoolean("ok", false)) {
                        callbacks.onStatus(
                                true,
                                obj.optBoolean("hooked", false),
                                obj.optInt("w", 320),
                                obj.optInt("h", 240),
                                obj.optInt("k1", 64),
                                obj.optInt("k2", 64),
                                obj.optInt("k3", 64),
                                obj.optInt("fader", 100)
                        );
                    }
                } else {
                    callbacks.onStatus(false, false, 320, 240, -1, -1, -1, -1);
                }
            } catch (Exception e) {
                callbacks.onStatus(false, false, 320, 240, -1, -1, -1, -1);
            } finally {
                if (conn != null) conn.disconnect();
            }
            sleepMs(2000);
        }
    }

    private void streamLoop() {
        while (running.get()) {
            HttpURLConnection conn = null;
            try {
                conn = net.openConnection(baseUrl + "/stream?fps=20");
                activeStreamConn = conn;
                conn.setConnectTimeout(2000);
                conn.setReadTimeout(5000);
                if (conn.getResponseCode() != 200) {
                    sleepMs(1000);
                    continue;
                }

                BufferedInputStream in = new BufferedInputStream(conn.getInputStream(), 32768);
                while (running.get()) {
                    String line = readLine(in);
                    if (line == null) break;
                    if (!line.startsWith("--")) continue;

                    int contentLength = -1;
                    while (true) {
                        String hdr = readLine(in);
                        if (hdr == null) throw new EOFException();
                        if (hdr.isEmpty()) break;
                        String low = hdr.toLowerCase();
                        if (low.startsWith("content-length:")) {
                            contentLength = Integer.parseInt(hdr.substring(15).trim());
                        }
                    }

                    if (contentLength > 0 && contentLength < 4 * 1024 * 1024) {
                        byte[] png = new byte[contentLength];
                        readFully(in, png, contentLength);
                        Bitmap bmp = BitmapFactory.decodeByteArray(png, 0, contentLength);
                        if (bmp != null) {
                            callbacks.onFrame(bmp);
                        }
                    }
                }
            } catch (Exception ignored) {
                sleepMs(900);
            } finally {
                activeStreamConn = null;
                if (conn != null) {
                    try { conn.disconnect(); } catch (Exception ignored) {}
                }
            }
        }
    }

    private static String readLine(InputStream in) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream(64);
        int prev = -1;
        int b;
        while ((b = in.read()) != -1) {
            if (b == '\n') {
                byte[] bytes = out.toByteArray();
                int len = bytes.length;
                if (len > 0 && prev == '\r') len--;
                return new String(bytes, 0, len, StandardCharsets.US_ASCII);
            }
            out.write(b);
            prev = b;
            if (out.size() > 1024) break;
        }
        return out.size() == 0 ? null : new String(out.toByteArray(), StandardCharsets.US_ASCII);
    }

    private static void readFully(InputStream in, byte[] dst, int len) throws IOException {
        int off = 0;
        while (off < len) {
            int r = in.read(dst, off, len - off);
            if (r < 0) throw new EOFException();
            off += r;
        }
    }

    private static String readSmallStream(InputStream in) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream(512);
        byte[] buf = new byte[512];
        int n;
        while ((n = in.read(buf)) > 0 && out.size() < 8192) {
            out.write(buf, 0, n);
        }
        in.close();
        return new String(out.toByteArray(), StandardCharsets.UTF_8);
    }

    private static void sleepMs(long ms) {
        try { Thread.sleep(ms); } catch (InterruptedException ignored) {}
    }
}
