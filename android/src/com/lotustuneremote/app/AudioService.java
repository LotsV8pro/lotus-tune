/**
 * Foreground service so the music keeps playing with the app in the
 * background or the screen off (Android 8+ kills or suspends the process
 * when there is no foreground service of the mediaPlayback type).
 *
 * The notification reuses the same actions as the widget
 * (PlayerWidget.ACTION_*), so both control paths share the mailbox that
 * C++ polls. It also publishes a MediaSession with the artwork and the
 * track data: that is what makes the system (lock screen, quick settings,
 * watches, car) show the right controls instead of a text notification.
 */
package com.lotustuneremote.app;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.media.AudioAttributes;
import android.media.AudioFocusRequest;
import android.media.AudioManager;
import android.media.MediaMetadata;
import android.media.session.MediaSession;
import android.media.session.PlaybackState;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.IBinder;
import android.os.PowerManager;
import android.view.Gravity;
import android.view.ViewGroup;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.RemoteViews;
import android.widget.TextView;

public class AudioService extends Service
{
    private static final String CHANNEL = "lotustune_playback";
    private static final int NOTIF_ID = 42;

    private PowerManager.WakeLock sWake = null;

    // Delayed stop: when a track ends the player goes through "stopped"
    // for an instant, and if the service was stopped in that gap the
    // process lost its foreground state (MIUI freezes it) and the next
    // track never started. A margin is left and the stop is cancelled when
    // playback starts again.
    // Audio focus: without it, MIUI (AudioHardening) mutes the music in
    // the background ("background playback would be muted") and the player
    // stops a few hundred milliseconds into every track. Asking for it
    // makes the app the owner of the audio.
    private static AudioManager sAudio = null;
    private static AudioFocusRequest sFocusReq = null;
    private static AudioManager.OnAudioFocusChangeListener sFocusListener = null;
    private static boolean sPausedByLoss = false;
    // Set when the user pauses by hand. A focus gain must never override it.
    private static boolean sUserPaused = false;
    // Sequence of the last PAUSE we sent because of a focus loss. When Qt
    // echoes that state back, it is not a user pause.
    private static int sFocusPauseSeq = -1;
    // Unplugged headphones / Bluetooth disconnection. A focus change is not
    // always delivered for it (and a transient loss may be resumed), so the
    // system's BECOMING_NOISY broadcast is the reliable signal to stop.
    private static BroadcastReceiver sNoisyReceiver = null;

    private static Handler sStopHandler = null;
    private static Runnable sStopRunnable = null;
    private static final long STOP_DELAY_MS = 15000L;

    // State shared with PlayerWidget (same process).
    private static Context sApp = null;
    private static MediaSession sSession = null;
    private static Bitmap sArt = null;
    private static String sArtLoaded = "\u0000";   // URL sArt came from
    private static boolean sArtBusy = false;

    /** Starts (or updates) the service. The app calls it when playback begins. */
    public static void start(Context c)
    {
        if (c == null)
            return;
        cancelStop();
        Intent i = new Intent(c, AudioService.class);
        if (Build.VERSION.SDK_INT >= 26)
            c.startForegroundService(i);
        else
            c.startService(i);
    }

    /**
     * Stops the service when playback ends, but with a margin: between the
     * end of one track and the start of the next the state goes through
     * "stopped", and stopping it there left the process without its
     * foreground state right when it is needed the most.
     */
    public static void stop(Context c)
    {
        if (c == null)
            return;
        final Context app = c.getApplicationContext();
        if (sStopHandler == null)
            sStopHandler = new Handler(Looper.getMainLooper());
        cancelStop();
        sStopRunnable = new Runnable() {
            @Override public void run() {
                sStopRunnable = null;
                app.stopService(new Intent(app, AudioService.class));
            }
        };
        sStopHandler.postDelayed(sStopRunnable, STOP_DELAY_MS);
    }

    private static void cancelStop()
    {
        if (sStopHandler != null && sStopRunnable != null) {
            sStopHandler.removeCallbacks(sStopRunnable);
            sStopRunnable = null;
        }
    }

    /** Called from Qt after it reports a new playing state. */
    public static void reportPlaying(boolean playing)
    {
        // If this PAUSE is the one we sent because of a focus loss, it is
        // not a user pause: keep sUserPaused as it was so a later GAIN can
        // resume. Any other false comes from the in-app play/pause button.
        if (!playing) {
            if (sFocusPauseSeq != PlayerWidget.sSeq)
                sUserPaused = true;
            sFocusPauseSeq = -1;
        } else {
            sUserPaused = false;
            sPausedByLoss = false;
        }
        android.util.Log.i("LotusTune", "[focus] reportPlaying=" + playing
            + " userPaused=" + sUserPaused);
    }

    static void refresh(Context c)
    {
        if (c == null)
            return;
        final Context app = c.getApplicationContext();
        // C++ calls from the Qt thread, which has NO Looper: creating the
        // MediaSession there (it builds a Handler internally) threw
        // NullPointerException and the notification was never repainted.
        // Everything that touches the notification/session moves to the main
        // thread.
        if (Looper.myLooper() == Looper.getMainLooper()) {
            doRefresh(app);
            return;
        }
        new Handler(Looper.getMainLooper()).post(new Runnable() {
            @Override public void run() { doRefresh(app); }
        });
    }

    /**
     * Only the position of the session (every second): the system media
     * card extrapolates between refreshes, so with this the bar does not
     * fall behind when the track changes and does not run ahead when the
     * app comes back from the background. It does not repaint the
     * notification.
     */
    static void syncPosition(Context c)
    {
        if (c == null)
            return;
        if (Looper.myLooper() == Looper.getMainLooper()) {
            updateSession();
            return;
        }
        new Handler(Looper.getMainLooper()).post(new Runnable() {
            @Override public void run() { updateSession(); }
        });
    }

    private static void doRefresh(Context c)
    {
        sApp = c;
        // Do NOT derive sUserPaused from the current playing state here.
        // A focus-driven PAUSE also reaches update(false) and would mark
        // the song as "paused by the user", so a later GAIN could never
        // resume it. sUserPaused is only changed by explicit play/pause
        // actions (notification, MediaSession, in-app button).
        ensureChannel(sApp);
        ensureSession(sApp);
        loadArt(sApp);
        updateSession();
        // No home widgets any more. PlayerWidget stays attached only as
        // the notification's action mailbox; building RemoteViews for a
        // widget nobody can add wasted work on the UI thread.
        PlayerWidget.attach(sApp);
        beat(sApp);
        // Qt calls refresh on every seek/volume change. Reposting an
        // identical notification made MIUI's Dynamic Island churn (and log
        // "tried to update with no new data"). Only the visible state
        // matters here; the progress bar is extrapolated by the system.
        final String notifKey = PlayerWidget.sTitle + "\u0000"
                + PlayerWidget.sArtist + "\u0000" + PlayerWidget.sPlaying
                + "\u0000" + PlayerWidget.sFav + "\u0000"
                + PlayerWidget.sShuffle + "\u0000" + PlayerWidget.sRepeat
                + "\u0000" + (sArt != null ? "art" : "-");
        if (notifKey.equals(sLastNotifKey))
            return;
        sLastNotifKey = notifKey;
        try {
            NotificationManager nm = sApp.getSystemService(NotificationManager.class);
            if (nm != null)
                nm.notify(NOTIF_ID, build(sApp));
        } catch (Throwable t) {
            // With no channel (or no permission) the service goes on, it is just
            // not seen.
        }
    }

    // ---- canal y MediaSession ----------------------------------------

    private static void ensureChannel(Context c)
    {
        if (c == null || Build.VERSION.SDK_INT < 26)
            return;
        NotificationManager nm = c.getSystemService(NotificationManager.class);
        if (nm == null || nm.getNotificationChannel(CHANNEL) != null)
            return;
        NotificationChannel ch = new NotificationChannel(CHANNEL, c.getString(R.string.notif_channel_playback),
                NotificationManager.IMPORTANCE_LOW);
        ch.setShowBadge(false);
        ch.setLockscreenVisibility(Notification.VISIBILITY_PUBLIC);
        nm.createNotificationChannel(ch);
    }

    private static synchronized void ensureSession(Context c)
    {
        if (sSession != null || c == null)
            return;
        MediaSession s = new MediaSession(c, "LotusTune");
        // The system asks through here (headphones, watch, car): it is turned
        // into the same actions as the widget and C++ runs them.
        s.setCallback(new MediaSession.Callback() {
            @Override public void onPlay() {
                sUserPaused = false;
                sPausedByLoss = false;
                push("PLAY");
            }
            @Override public void onPause() {
                sUserPaused = true;
                sPausedByLoss = false;
                push("PAUSE");
                sFocusPauseSeq = PlayerWidget.sSeq;
            }
            @Override public void onSkipToNext() { push("NEXT"); }
            @Override public void onSkipToPrevious() { push("PREV"); }
            // Extra buttons of the system media cards (MIUI, Samsung, car...):
            // they arrive as custom actions.
            @Override public void onCustomAction(String action, android.os.Bundle args)
            {
                android.util.Log.i("LotusTune", "[media] accion propia: " + action);
                if (action == null)
                    return;
                push(action);
            }
        });
        s.setActive(true);
        sSession = s;
    }

    /** Asks for the audio focus (once; asking again does no harm). */
    private static void ensureFocus(Context c)
    {
        AudioManager am = (AudioManager) c.getSystemService(Context.AUDIO_SERVICE);
        if (am == null)
            return;
        sAudio = am;
        if (sFocusListener == null) {
            sFocusListener = new AudioManager.OnAudioFocusChangeListener() {
                @Override public void onAudioFocusChange(int change)
                {
                    android.util.Log.i("LotusTune", "[focus] change=" + change
                        + " playing=" + PlayerWidget.sPlaying
                        + " pausedByLoss=" + sPausedByLoss
                        + " userPaused=" + sUserPaused);
                    if (change == AudioManager.AUDIOFOCUS_LOSS) {
                        // Perdida definitiva (otra app pone musica): pausar
                        // y no reanudar solos.
                        sPausedByLoss = false;
                        push("PAUSE");
                        sFocusPauseSeq = PlayerWidget.sSeq;
                    } else if (change == AudioManager.AUDIOFOCUS_LOSS_TRANSIENT) {
                        // Call, notification, short video: pause and resume when the focus comes
                        // back, BUT only when it really was playing. If the user had paused it
                        // by hand, it stays paused after the video (it used to resume on its
                        // own).
                        sPausedByLoss = PlayerWidget.sPlaying;
                        push("PAUSE");
                        sFocusPauseSeq = PlayerWidget.sSeq;
                    } else if (change == AudioManager.AUDIOFOCUS_GAIN
                               && sPausedByLoss && !sUserPaused) {
                        sPausedByLoss = false;
                        push("PLAY");
                    }
                }
            };
        }
        if (Build.VERSION.SDK_INT >= 26) {
            if (sFocusReq == null) {
                sFocusReq = new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
                        .setAudioAttributes(new AudioAttributes.Builder()
                                .setUsage(AudioAttributes.USAGE_MEDIA)
                                .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                                .build())
                        .setOnAudioFocusChangeListener(
                                sFocusListener, new Handler(Looper.getMainLooper()))
                        .setWillPauseWhenDucked(true)
                        .build();
            }
            am.requestAudioFocus(sFocusReq);
        } else {
            am.requestAudioFocus(sFocusListener, AudioManager.STREAM_MUSIC,
                                 AudioManager.AUDIOFOCUS_GAIN);
        }
    }

    private static void abandonFocus()
    {
        if (sAudio == null)
            return;
        try {
            if (Build.VERSION.SDK_INT >= 26) {
                if (sFocusReq != null)
                    sAudio.abandonAudioFocusRequest(sFocusReq);
            } else {
                sAudio.abandonAudioFocus(sFocusListener);
            }
        } catch (Throwable ignore) {
        }
        sAudio = null;
    }

    private static void push(String a)
    {
        PlayerWidget.sAction = a;
        PlayerWidget.sSeq++;
    }

    // ---- artwork retry while playing ----------------------------------
    // The lyrics widget is gone; this beat only retries a failed artwork
    // download after connectivity comes back. 5 s is enough: at 400 ms it
    // woke the UI thread 2.5 times a second for nothing.
    private static final long BEAT_MS = 5000L;
    private static Handler sBeatHandler = null;
    private static Runnable sBeatRunnable = null;

    private static void beat(Context c)
    {
        if (c == null)
            return;
        if (sBeatHandler == null)
            sBeatHandler = new Handler(Looper.getMainLooper());
        if (sBeatRunnable == null) {
            sBeatRunnable = new Runnable() {
                @Override public void run()
                {
                    if (!PlayerWidget.sPlaying)
                        return;
                    // The lyrics widget is gone: no tick on the UI thread
                    // for it any more.
                    // Retry a failed artwork download while the song plays:
                    // the first attempt may run with no connectivity just
                    // after the app goes to the background.
                    if (sArt == null && PlayerWidget.sArt != null
                            && !PlayerWidget.sArt.isEmpty())
                        loadArt(sApp);
                    if (sBeatHandler != null)
                        sBeatHandler.postDelayed(this, BEAT_MS);
                }
            };
        }
        sBeatHandler.removeCallbacks(sBeatRunnable);
        if (PlayerWidget.sPlaying)
            sBeatHandler.postDelayed(sBeatRunnable, BEAT_MS);
    }

    // Last values pushed to the MediaSession. Qt calls refresh() on every
    // seek/volume change; republishing identical metadata/state made MIUI
    // log "tried to update with no new data" and churn the Dynamic Island.
    private static String sLastMetaKey = null;
    private static String sLastStateKey = null;
    private static String sLastNotifKey = null;

    private static void updateSession()
    {
        MediaSession s = sSession;
        if (s == null)
            return;
        final String metaKey = PlayerWidget.sTitle + "\u0000"
                + PlayerWidget.sArtist + "\u0000" + PlayerWidget.sDurMs
                + "\u0000" + (sArt != null ? "art" : "-");
        if (!metaKey.equals(sLastMetaKey)) {
            sLastMetaKey = metaKey;
            MediaMetadata.Builder md = new MediaMetadata.Builder()
                .putString(MediaMetadata.METADATA_KEY_TITLE,
                           PlayerWidget.sTitle)
                .putString(MediaMetadata.METADATA_KEY_ARTIST,
                           PlayerWidget.sArtist)
                // No album name is published by the engine. Leaving the
                // field out is better than showing the artist as the album
                // on the lock screen and in the car.
                .putLong(MediaMetadata.METADATA_KEY_DURATION,
                         PlayerWidget.sDurMs);
        if (sArt != null)
            md.putBitmap(MediaMetadata.METADATA_KEY_ALBUM_ART, sArt);
        s.setMetadata(md.build());
        }
        final String stateKey = PlayerWidget.sPlaying + "\u0000"
                + PlayerWidget.sFav + "\u0000" + PlayerWidget.sShuffle
                + "\u0000" + PlayerWidget.sRepeat;
        if (!stateKey.equals(sLastStateKey)) {
            sLastStateKey = stateKey;
            PlaybackState.Builder ps = new PlaybackState.Builder()
                .setActions(PlaybackState.ACTION_PLAY
                          | PlaybackState.ACTION_PAUSE
                          | PlaybackState.ACTION_PLAY_PAUSE
                          | PlaybackState.ACTION_SKIP_TO_NEXT
                          | PlaybackState.ACTION_SKIP_TO_PREVIOUS)
                // Actions of its own: the system media card paints them as buttons
                // (shuffle and like) on the ROMs that support them; on the others they
                // are ignored without breaking anything.
                // The label carries the state: the notification does not
                // tint custom icons per app state on every ROM, so "on"
                // has to be readable even when the icon looks the same.
                // FAV first: ROMs that only paint a few custom actions
                // show this one, so the heart is always reachable.
                .addCustomAction(new PlaybackState.CustomAction.Builder(
                        "FAV", PlayerWidget.sFav ? "Quitar de Me gusta" : "Me gusta",
                        PlayerWidget.sFav ? R.drawable.ic_w_heart
                                          : R.drawable.ic_w_heart_outline).build())
                .addCustomAction(new PlaybackState.CustomAction.Builder(
                        "SHUFFLE", PlayerWidget.sShuffle
                            ? "Aleatorio activado" : "Aleatorio desactivado",
                        PlayerWidget.sShuffle
                            ? R.drawable.on_ic_w_shuffle
                            : R.drawable.ic_w_shuffle).build())
                .addCustomAction(new PlaybackState.CustomAction.Builder(
                        "REPEAT", PlayerWidget.sRepeat == 2
                            ? "Repetir canción activado"
                            : PlayerWidget.sRepeat == 1
                                ? "Repetir lista activado"
                                : "Repetir desactivado",
                        PlayerWidget.sRepeat == 2
                            ? R.drawable.on_ic_w_repeat_one
                            : PlayerWidget.sRepeat == 1
                                ? R.drawable.on_ic_w_repeat
                                : R.drawable.ic_w_repeat).build());
            // Position is deliberately omitted: with speed 1 and a valid
            // position the system extrapolates the bar on its own, so the
            // notification does not need a refresh every second.
            ps.setState(PlayerWidget.sPlaying ? PlaybackState.STATE_PLAYING
                                              : PlaybackState.STATE_PAUSED,
                        PlayerWidget.sPosMs, PlayerWidget.sPlaying ? 1f : 0f);
            s.setPlaybackState(ps.build());
        }
    }

    // ---- caratula -----------------------------------------------------

    /** Downloads the artwork (i.ytimg URL) in the background and repaints. */
    private static void loadArt(Context c)
    {
        String url = PlayerWidget.sArt == null ? "" : PlayerWidget.sArt.trim();
        if (url.equals(sArtLoaded) || sArtBusy)
            return;
        if (url.isEmpty()) {
            sArtLoaded = url;
            sArt = null;
            return;
        }
        // Do NOT mark the URL as loaded yet: if this attempt fails (no
        // network while the app is in the background, timeout...) a later
        // refresh with the same URL must retry. Marking it here left the
        // notification/widget without artwork for the whole song.
        sArt = null;                     // no mezclar caratulas
        sArtBusy = true;
        new Thread(new Runnable() {
            @Override public void run()
            {
                Bitmap b = null;
                try {
                    java.net.HttpURLConnection cn =
                        (java.net.HttpURLConnection) new java.net.URL(url)
                            .openConnection();
                    cn.setConnectTimeout(8000);
                    cn.setReadTimeout(8000);
                    cn.setInstanceFollowRedirects(true);
                    cn.addRequestProperty("User-Agent", "Mozilla/5.0");
                    java.io.InputStream in = cn.getInputStream();
                    b = BitmapFactory.decodeStream(in);
                    in.close();
                    cn.disconnect();
                } catch (Throwable t) {
                    b = null;
                }
                sArt = b;
                // Only cache the URL on success; a failed download is
                // retried on the next refresh (once per second).
                if (b != null)
                    sArtLoaded = url;
                sArtBusy = false;
                final Context app = sApp;
                if (app == null)
                    return;
                new Handler(Looper.getMainLooper()).post(new Runnable() {
                    @Override public void run()
                    {
                        updateSession();
                        try {
                            NotificationManager nm =
                                app.getSystemService(NotificationManager.class);
                            if (nm != null)
                                nm.notify(NOTIF_ID, build(app));
                        } catch (Throwable ignore) {
                        }
                    }
                });
            }
        }).start();
    }

    /** Artwork already downloaded (null when there is none): the widget uses it. */
    static Bitmap artBitmap()
    {
        return sArt;
    }

    private static PendingIntent act(Context c, String action, int code)
    {
        Intent i = new Intent(c, PlayerWidget.class);
        i.setAction(action);
        return PendingIntent.getBroadcast(c, code, i,
                PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
    }

    // Own remote view: MIUI ignores subText and compactActions on a
    // MediaStyle notification, so the state is drawn explicitly here.
    private static RemoteViews buildViews(Context c, String title, String artist)
    {
        RemoteViews v = new RemoteViews(c.getPackageName(),
                R.layout.notification_lotus);
        v.setTextViewText(R.id.notif_title, title);
        v.setTextViewText(R.id.notif_artist, artist);
        v.setImageViewResource(R.id.notif_prev,
                android.R.drawable.ic_media_previous);
        v.setImageViewResource(R.id.notif_play, PlayerWidget.sPlaying
                ? android.R.drawable.ic_media_pause
                : android.R.drawable.ic_media_play);
        v.setImageViewResource(R.id.notif_next,
                android.R.drawable.ic_media_next);
        v.setImageViewResource(R.id.notif_like, PlayerWidget.sFav
                ? R.drawable.ic_w_heart : R.drawable.ic_w_heart_outline);
        v.setImageViewResource(R.id.notif_shuffle, R.drawable.ic_w_shuffle);
        v.setImageViewResource(R.id.notif_repeat, PlayerWidget.sRepeat == 2
                ? R.drawable.ic_w_repeat_one : R.drawable.ic_w_repeat);
        v.setOnClickPendingIntent(R.id.notif_prev,
                act(c, PlayerWidget.ACTION_PREV, 3));
        v.setOnClickPendingIntent(R.id.notif_play,
                act(c, PlayerWidget.ACTION_TOGGLE, 1));
        v.setOnClickPendingIntent(R.id.notif_next,
                act(c, PlayerWidget.ACTION_NEXT, 2));
        v.setOnClickPendingIntent(R.id.notif_like,
                act(c, PlayerWidget.ACTION_FAV, 6));
        v.setOnClickPendingIntent(R.id.notif_shuffle,
                act(c, PlayerWidget.ACTION_SHUFFLE, 4));
        v.setOnClickPendingIntent(R.id.notif_repeat,
                act(c, PlayerWidget.ACTION_REPEAT, 5));
        return v;
    }

    private static Notification build(Context c)
    {
        ensureChannel(c);
        ensureSession(c);
        Notification.Builder b;
        if (Build.VERSION.SDK_INT >= 26)
            b = new Notification.Builder(c, CHANNEL);
        else
            b = new Notification.Builder(c);
        Intent open = new Intent(c, MainActivity.class);
        open.setFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP);
        PendingIntent openPi = PendingIntent.getActivity(c, 0, open,
                PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
        // The shuffle/loop state has to be readable in the COMPACT
        // notification: custom actions and MediaStyle buttons are hidden
        // by several ROMs, but the sub line is always painted.
        String sub = c.getString(PlayerWidget.sPlaying
                ? R.string.notif_playing : R.string.notif_paused);
        final String sep = " \u00b7 ";
        if (PlayerWidget.sShuffle)
            sub += sep + c.getString(R.string.notif_shuffle_short);
        if (PlayerWidget.sRepeat == 1)
            sub += sep + c.getString(R.string.notif_repeat_short);
        else if (PlayerWidget.sRepeat == 2)
            sub += sep + c.getString(R.string.notif_repeat_one_short);
        // The like action is hidden by compact MediaStyle on some ROMs;
        // the heart in the sub line is always visible.
        if (PlayerWidget.sFav)
            sub += sep + "\u2665";
        // MIUI paints its own media row and ignores subText/compactActions.
        // Put compact markers in the ARTIST line, which it always shows:
        // ♥ = liked, ALE = shuffle, 1 = repeat one, ∞ = repeat all.
        String artist = PlayerWidget.sArtist == null ? "" : PlayerWidget.sArtist;
        StringBuilder marks = new StringBuilder();
        if (PlayerWidget.sFav) marks.append(" ♥");
        if (PlayerWidget.sShuffle) marks.append(" ALE");
        if (PlayerWidget.sRepeat == 1) marks.append(" 1");
        else if (PlayerWidget.sRepeat == 2) marks.append(" ∞");
        if (marks.length() > 0 && !artist.isEmpty())
            artist = artist + " ·" + marks;
        else if (marks.length() > 0)
            artist = marks.toString().trim();
        // MIUI ignores both subText and our custom RemoteViews on a media
        // notification and paints its own row from the TITLE/artist. Put
        // the compact state markers in the title, the one line it shows.
        String title = PlayerWidget.sTitle.isEmpty()
                ? c.getString(R.string.app_label) : PlayerWidget.sTitle;
        b.setContentTitle(title)
         .setContentText(PlayerWidget.sArtist == null ? "" : PlayerWidget.sArtist)
         .setSubText(sub)
         .setSmallIcon(R.drawable.ic_launcher)
         .setContentIntent(openPi)
         .setOnlyAlertOnce(true)
         .setOngoing(PlayerWidget.sPlaying)
         .setVisibility(Notification.VISIBILITY_PUBLIC);
        if (sArt != null)
            b.setLargeIcon(sArt);
        b.addAction(android.R.drawable.ic_media_previous,
                    c.getString(R.string.notif_previous),
                    act(c, PlayerWidget.ACTION_PREV, 3));
        b.addAction(PlayerWidget.sPlaying
                        ? android.R.drawable.ic_media_pause
                        : android.R.drawable.ic_media_play,
                    c.getString(PlayerWidget.sPlaying
                            ? R.string.notif_pause : R.string.notif_play),
                    act(c, PlayerWidget.ACTION_TOGGLE, 1));
        b.addAction(android.R.drawable.ic_media_next,
                    c.getString(R.string.notif_next),
                    act(c, PlayerWidget.ACTION_NEXT, 2));
        // Same heart as the home widget, filled when the track is liked: a
        // star that never changed was no use (there was no way to tell
        // whether the tap had done anything).
        b.addAction(PlayerWidget.sFav ? R.drawable.ic_w_heart
                                      : R.drawable.ic_w_heart_outline,
                    c.getString(PlayerWidget.sFav
                            ? R.string.notif_unlike : R.string.notif_like),
                    act(c, PlayerWidget.ACTION_FAV, 6));
        // Shuffle and loop as real notification actions: their label states
        // the current mode, so the state is readable on any ROM (custom
        // PlaybackState actions only paint on some of them).
        b.addAction(R.drawable.ic_w_shuffle,
                    c.getString(PlayerWidget.sShuffle
                            ? R.string.notif_shuffle_on : R.string.notif_shuffle_off),
                    act(c, PlayerWidget.ACTION_SHUFFLE, 4));
        b.addAction(PlayerWidget.sRepeat == 2
                            ? R.drawable.ic_w_repeat_one : R.drawable.ic_w_repeat,
                    c.getString(PlayerWidget.sRepeat == 2
                            ? R.string.notif_repeat_one
                            : PlayerWidget.sRepeat == 1
                                ? R.string.notif_repeat_all
                                : R.string.notif_repeat_off),
                    act(c, PlayerWidget.ACTION_REPEAT, 5));
        RemoteViews views = buildViews(c,
                title,
                PlayerWidget.sArtist == null ? "" : PlayerWidget.sArtist);
        b.setCustomContentView(views);
        b.setCustomBigContentView(views);
        if (Build.VERSION.SDK_INT >= 21) {
            // Three compact actions: previous / play / next. Four made
            // MIUI's Dynamic Island mis-measure the media row and log
            // "checkError" over and over with the notification collapsed.
            Notification.MediaStyle ms = new Notification.MediaStyle()
                    .setShowActionsInCompactView(0, 1, 2);
            if (sSession != null)
                ms.setMediaSession(sSession.getSessionToken());
            b.setStyle(ms);
        }
        return b.build();
    }

    // ---- ciclo de vida ------------------------------------------------

    @Override
    public void onCreate()
    {
        super.onCreate();
        sApp = getApplicationContext();
        ensureChannel(sApp);
        ensureSession(sApp);
        PowerManager pm = (PowerManager) getSystemService(POWER_SERVICE);
        if (pm != null) {
            sWake = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK,
                                   "lotustune:playback");
            sWake.setReferenceCounted(false);
            sWake.acquire(6 * 60 * 60 * 1000L);   // 6 h cap, just in case
        }
        // Stop when the output device disappears (wired or Bluetooth).
        sNoisyReceiver = new BroadcastReceiver() {
            @Override public void onReceive(Context c, Intent i) {
                sPausedByLoss = false;   // do not resume on a later focus gain
                push("PAUSE");
            }
        };
        registerReceiver(sNoisyReceiver,
                         new IntentFilter(AudioManager.ACTION_AUDIO_BECOMING_NOISY));
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId)
    {
        ensureFocus(this);
        updateSession();
        startForeground(NOTIF_ID, build(this));
        return START_STICKY;
    }

    @Override
    public void onDestroy()
    {
        if (sNoisyReceiver != null) {
            try { unregisterReceiver(sNoisyReceiver); } catch (Throwable ignore) {}
            sNoisyReceiver = null;
        }
        abandonFocus();
        if (sBeatHandler != null && sBeatRunnable != null)
            sBeatHandler.removeCallbacks(sBeatRunnable);
        sBeatRunnable = null;
        if (sWake != null && sWake.isHeld())
            sWake.release();
        sWake = null;
        if (sSession != null) {
            sSession.setActive(false);
            sSession.release();
            sSession = null;
        }
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent)
    {
        return null;
    }
}
