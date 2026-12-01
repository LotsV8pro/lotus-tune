/**
 * Buzon de acciones de la notificacion. Los botones de la notificacion
 * envian broadcasts aqui; el C++ los sondea sin bloquear ni traer la app
 * al frente. No hay widgets de inicio: esta clase solo recibe acciones.
 *
 * Acciones: TOGGLE (play/pausa), NEXT, PREV, SHUFFLE, REPEAT, FAV.
 */
package com.lotustuneremote.app;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;

public class PlayerWidget extends BroadcastReceiver
{
    public static final String ACTION_TOGGLE =
        "com.lotustuneremote.app.WIDGET_TOGGLE";
    public static final String ACTION_NEXT =
        "com.lotustuneremote.app.WIDGET_NEXT";
    public static final String ACTION_PREV =
        "com.lotustuneremote.app.WIDGET_PREV";
    public static final String ACTION_SHUFFLE =
        "com.lotustuneremote.app.WIDGET_SHUFFLE";
    public static final String ACTION_REPEAT =
        "com.lotustuneremote.app.WIDGET_REPEAT";
    public static final String ACTION_FAV =
        "com.lotustuneremote.app.WIDGET_FAV";

    // Mailbox for C++: the last action asked for and its sequence number.
    public static volatile String sAction = "";
    public static volatile int sSeq = 0;

    // State the app paints.
    public static volatile String sTitle = "Lotus Tune";
    public static volatile String sArtist = "";
    // URL of the artwork: AudioService downloads it (same class, same
    // process) and the widget receives it already as a bitmap when it is
    // repainted.
    public static volatile String sArt = "";
    public static volatile boolean sPlaying = false;
    public static volatile boolean sShuffle = false;
    public static volatile int sRepeat = 0;      // 0 off, 1 todo, 2 una
    public static volatile boolean sFav = false;
    public static volatile long sPosMs = 0;
    public static volatile long sDurMs = 0;

    private static Context sCtx = null;

    /** La app llama esto al arrancar (QNativeInterface::QAndroidApplication). */
    public static void attach(Context c)
    {
        if (c != null)
            sCtx = c.getApplicationContext();
    }

    /** Estado nuevo desde la app. */
    public static void update(String title, String artist, boolean playing,
                              boolean shuffle, int repeat, boolean fav,
                              String art, long posMs, long durMs)
    {
        sTitle = title == null ? "" : title;
        sArtist = artist == null ? "" : artist;
        sArt = art == null ? "" : art;
        sPosMs = Math.max(0, posMs);
        sDurMs = Math.max(0, durMs);
        sPlaying = playing;
        sShuffle = shuffle;
        sRepeat = repeat;
        sFav = fav;
        // No home widgets: this class is only the notification's action
        // mailbox. Building RemoteViews here wasted work on every update.
    }

    /** Solo la posicion: kept for the state, no widget to repaint. */
    public static void progress(long posMs)
    {
        sPosMs = Math.max(0, posMs);
    }

    public static String pendingAction()
    {
        return sAction;
    }

    public static int pendingSeq()
    {
        return sSeq;
    }

    public static void clearAction()
    {
        sAction = "";
    }

    @Override
    public void onReceive(Context context, Intent intent)
    {
        sCtx = context.getApplicationContext();
        // Accept playback actions only from our own PendingIntents; the
        // receiver is not exported, but a bare broadcast must not skip
        // tracks either.
        final String a = intent.getAction();
        if (a != null && context.getPackageName().equals(intent.getPackage()))
            dispatch(sCtx, a);
    }

    /**
     * A notification button: leave the request in the C++ mailbox. There
     * are no home widgets to repaint any more.
     */
    static void dispatch(Context c, String a)
    {
        if (a == null)
            return;
        if (a.equals(ACTION_TOGGLE)) {
            final boolean guessed = !sPlaying;
            sPlaying = guessed;        // respuesta inmediata en la notificacion
            sAction = "TOGGLE";
            final int mySeq = ++sSeq;
            // The C++ may be busy resolving and never consume the action.
            // If it has not been picked up in 2 s, undo the guess so the
            // notification does not show "pause" with the music stopped.
            new android.os.Handler(android.os.Looper.getMainLooper())
                .postDelayed(new Runnable() {
                    @Override public void run() {
                        if (sSeq == mySeq && sAction.equals("TOGGLE"))
                            sPlaying = !guessed;
                    }
                }, 2000);
        } else if (a.equals(ACTION_NEXT)) {
            sAction = "NEXT";
            sSeq++;
        } else if (a.equals(ACTION_PREV)) {
            sAction = "PREV";
            sSeq++;
        } else if (a.equals(ACTION_SHUFFLE)) {
            sAction = "SHUFFLE";
            sSeq++;
        } else if (a.equals(ACTION_REPEAT)) {
            sAction = "REPEAT";
            sSeq++;
        } else if (a.equals(ACTION_FAV)) {
            sAction = "FAV";
            sSeq++;
        } else {
            return;
        }
    }

}
