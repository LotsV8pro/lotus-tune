/**
 * Descarga del audio de una pista con el stack HTTP del sistema
 * (HttpsURLConnection): es el mismo que usan OkHttp/Media3/Chrome, y el
 * único que los nodos de medios del operador no rechazan con 403 (Qt usa
 * su propio TLS y las peticiones equivalentes se rechazan al azar).
 *
 * El C++ arranca la descarga y sondea sStatus/sBytes (nunca bloquea el
 * hilo de la UI, igual que WebViewSolver).
 *
 * Estados: "idle" | "working" | "done" | "error:<motivo>"
 */
package com.lotustuneremote.app;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;

import android.util.Log;

public class MediaFetch
{
    public static volatile String sStatus = "idle";
    public static volatile String sId = "";
    public static volatile long sBytes = 0;

    private static volatile boolean sCancel = false;
    private static final Object sLock = new Object();

    // El UA de un navegador Android: los proxies del operador rechazan
    // perfiles "raros" (TV, vacíos) con 403 sobre el mismo nodo.
    private static final String UA =
        "Mozilla/5.0 (Linux; Android 14; Pixel 8) AppleWebKit/537.36"
        + " (KHTML, like Gecko) Chrome/130.0.0.0 Mobile Safari/537.36";

    public static void start(final String id, final String url, final String path)
    {
        synchronized (sLock) {
            sCancel = true;         // cancela la anterior (si hubiera)
            sId = id;
            sBytes = 0;
            sStatus = "working";
            sCancel = false;
        }
        Log.i("LotusTune", "[fetch] start " + id);
        Thread t = new Thread(new Runnable() {
            @Override
            public void run() { fetch(id, url, path); }
        }, "lt-media-fetch");
        t.setDaemon(true);
        t.start();
    }

    public static void cancel()
    {
        sCancel = true;
    }

    public static String status()
    {
        return sStatus;
    }

    public static String id()
    {
        return sId;
    }

    public static long bytes()
    {
        return sBytes;
    }

    private static void setStatus(String id, String status)
    {
        // The id and the status must change as one step: an old thread may
        // finish between the new id and the new "working" and overwrite it.
        synchronized (sLock) {
            if (id.equals(sId))
                sStatus = status;
        }
    }

    private static void fetch(String id, String url, String path)
    {
        File part = new File(path + ".part");
        File dst = new File(path);
        try {
            HttpURLConnection c = (HttpURLConnection) new URL(url).openConnection();
            c.setInstanceFollowRedirects(true);
            c.setUseCaches(false);
            c.setConnectTimeout(8000);
            c.setReadTimeout(15000);
            c.setRequestProperty("User-Agent", UA);
            c.setRequestProperty("Accept", "*/*");
            c.setRequestProperty("Accept-Encoding", "identity");
            c.setRequestProperty("Accept-Language", "es-ES,es;q=0.9,en;q=0.8");
            c.setRequestProperty("Range", "bytes=0-");
            Log.i("LotusTune", "[fetch] conectando " + new URL(url).getHost());
            int code = c.getResponseCode();
            Log.i("LotusTune", "[fetch] http " + code);
            if (code != 200 && code != 206) {
                setStatus(id, "error:http" + code);
                c.disconnect();
                return;
            }
            long total = c.getContentLengthLong();
            Log.i("LotusTune", "[fetch] total " + total);
            FileOutputStream out = new FileOutputStream(part, false);
            InputStream in = null;
            try {
                in = c.getInputStream();
                byte[] buf = new byte[64 * 1024];
                int n;
                long got = 0;
                while ((n = in.read(buf)) > 0) {
                    if (sCancel || !id.equals(sId))
                        throw new java.io.IOException("cancelado");
                    out.write(buf, 0, n);
                    got += n;
                    synchronized (sLock) {
                        if (id.equals(sId))
                            sBytes = got;
                    }
                }
                out.flush();
                out.getFD().sync();
                if (total > 0 && got != total)
                    throw new java.io.IOException("incompleto " + got + "/" + total);
            } finally {
                // Without closing the stream the socket stays open until the
                // 15 s read timeout, so cancel() looks like it did nothing.
                if (in != null) try { in.close(); } catch (Throwable ignored) { }
                out.close();
                c.disconnect();
            }
            if (dst.exists() && !dst.delete())
                throw new java.io.IOException("no se pudo reemplazar " + dst);
            if (!part.renameTo(dst))
                throw new java.io.IOException("no se pudo renombrar " + part);
            Log.i("LotusTune", "[fetch] done " + dst.getName() + " " + dst.length());
            setStatus(id, "done");
        } catch (Throwable t) {
            Log.w("LotusTune", "[fetch] fallo " + t.getClass().getSimpleName()
                  + ": " + t.getMessage());
            try { part.delete(); } catch (Throwable ignored) { }
            setStatus(id, "error:" + t.getClass().getSimpleName() + ":"
                      + String.valueOf(t.getMessage()));
        }
    }
}
