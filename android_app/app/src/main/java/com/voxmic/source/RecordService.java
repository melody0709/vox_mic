package com.voxmic.source;

import android.Manifest;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.util.Log;

import androidx.core.app.NotificationCompat;
import androidx.core.app.NotificationManagerCompat;
import androidx.core.content.ContextCompat;

import java.io.FileDescriptor;
import java.io.PrintWriter;

public class RecordService extends Service {
    private static final String ACTION_RECORD = "com.voxmic.source.RECORD";
    private static final String ACTION_STOP = "com.voxmic.source.STOP";
    private static final String EXTRA_NS = "ns_enabled";
    private static final String EXTRA_AEC = "aec_enabled";
    private static final String EXTRA_AGC = "agc_enabled";
    private static final String PREFS_NAME = "voxmic_prefs";

    private static final String CHANNEL_ID = "voxmicsource";
    private static final int NOTIFICATION_ID = 1;

    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private volatile RecordThread recorderThread;
    private boolean foregroundStarted;
    private boolean restartRequested;
    private boolean destroyed;
    private int latestStartId;
    private boolean mNsEnabled = true;
    private boolean mAecEnabled = true;
    private boolean mAgcEnabled = true;

    public static void start(Context context, boolean ns, boolean aec, boolean agc) {
        Intent intent = new Intent(context, RecordService.class)
                .setAction(ACTION_RECORD)
                .putExtra(EXTRA_NS, ns)
                .putExtra(EXTRA_AEC, aec)
                .putExtra(EXTRA_AGC, agc);
        ContextCompat.startForegroundService(context, intent);
    }

    private boolean hasRecordAudioPermission() {
        return ContextCompat.checkSelfPermission(this, Manifest.permission.RECORD_AUDIO)
                == PackageManager.PERMISSION_GRANTED;
    }

    @Override
    public void onCreate() {
        super.onCreate();
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            NotificationChannel channel = new NotificationChannel(CHANNEL_ID,
                    getString(R.string.app_name), NotificationManager.IMPORTANCE_LOW);
            getNotificationManager().createNotificationChannel(channel);
        }
    }

    private boolean startMicrophoneForeground() {
        if (foregroundStarted) return true;
        Notification notification = createNotificationStarting();
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                startForeground(NOTIFICATION_ID, notification,
                        ServiceInfo.FOREGROUND_SERVICE_TYPE_MICROPHONE);
            } else {
                startForeground(NOTIFICATION_ID, notification);
            }
            foregroundStarted = true;
        } catch (SecurityException | IllegalStateException e) {
            Log.w(App.TAG, "Microphone foreground start denied", e);
        }
        return foregroundStarted;
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent != null && ACTION_STOP.equals(intent.getAction())) {
            Log.i(App.TAG, "Received ACTION_STOP");
            latestStartId = startId;
            restartRequested = false;
            if (recorderThread == null) stopSelf(startId);
            else recorderThread.interrupt();
            return START_NOT_STICKY;
        }

        // Resolve the system foreground-start request even if mic access was revoked.
        if (!startMicrophoneForeground() || !hasRecordAudioPermission()) {
            Log.w(App.TAG, "Mic service unavailable; open VoxMic Source to grant access");
            stopSelf(startId);
            return START_NOT_STICKY;
        }
        latestStartId = startId;

        SharedPreferences prefs = getSharedPreferences(PREFS_NAME, MODE_PRIVATE);
        boolean ns = prefs.getBoolean(EXTRA_NS, true);
        boolean aec = prefs.getBoolean(EXTRA_AEC, true);
        boolean agc = prefs.getBoolean(EXTRA_AGC, true);

        if (intent != null) {
            boolean updated = false;
            if (intent.hasExtra(EXTRA_NS)) {
                ns = intent.getBooleanExtra(EXTRA_NS, ns);
                updated = true;
            }
            if (intent.hasExtra(EXTRA_AEC)) {
                aec = intent.getBooleanExtra(EXTRA_AEC, aec);
                updated = true;
            }
            if (intent.hasExtra(EXTRA_AGC)) {
                agc = intent.getBooleanExtra(EXTRA_AGC, agc);
                updated = true;
            }
            if (updated) {
                prefs.edit()
                        .putBoolean(EXTRA_NS, ns)
                        .putBoolean(EXTRA_AEC, aec)
                        .putBoolean(EXTRA_AGC, agc)
                        .commit();
            }
        } else {
            Log.i(App.TAG, "Service restarted with null intent, restored prefs");
        }

        boolean changed = ns != mNsEnabled || aec != mAecEnabled || agc != mAgcEnabled;
        mNsEnabled = ns;
        mAecEnabled = aec;
        mAgcEnabled = agc;

        if (recorderThread == null) {
            startRecorderThread();
        } else if (changed || recorderThread.isInterrupted()) {
            restartRequested = true;
            recorderThread.interrupt();
        }
        return START_STICKY;
    }

    private void startRecorderThread() {
        recorderThread = new RecordThread(this, mNsEnabled, mAecEnabled, mAgcEnabled);
        recorderThread.start();
    }

    void recorderFinished(RecordThread finished) {
        mainHandler.post(() -> {
            if (recorderThread != finished) return;
            recorderThread = null;
            if (destroyed) return;
            if (restartRequested) {
                restartRequested = false;
                startRecorderThread();
            } else {
                stopSelf(latestStartId);
            }
        });
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    @Override
    protected void dump(FileDescriptor fd, PrintWriter writer, String[] args) {
        RecordThread thread = recorderThread;
        writer.println(thread != null && thread.isListening()
                ? "VoxMic listener: ALIVE" : "VoxMic listener: DEAD");
    }

    @Override
    public void onDestroy() {
        destroyed = true;
        if (recorderThread != null) recorderThread.interrupt();
        stopForeground(true);
        super.onDestroy();
    }

    void updateRecorderNotification(RecordThread thread, boolean streaming) {
        mainHandler.post(() -> {
            if (destroyed || recorderThread != thread || thread.isInterrupted()) return;
            if (streaming) showNotificationEstablished();
            else showNotificationListening();
        });
    }

    private void showNotificationListening() {
        Notification notification = new NotificationCompat.Builder(this, CHANNEL_ID)
                .addAction(createStopAction())
                .setContentTitle(getString(R.string.app_name))
                .setContentText(getText(R.string.notification_waiting))
                .setSmallIcon(R.drawable.voxmic_streaming)
                .setVisibility(NotificationCompat.VISIBILITY_PUBLIC)
                .build();
        getNotificationManager().notify(NOTIFICATION_ID, notification);
    }

    private void showNotificationEstablished() {
        Notification notification = new NotificationCompat.Builder(this, CHANNEL_ID)
                .addAction(createStopAction())
                .setColor(ContextCompat.getColor(this, R.color.ic_launcher_background))
                .setContentTitle(getString(R.string.app_name))
                .setContentText(getText(R.string.notification_forwarding))
                .setSmallIcon(R.drawable.voxmic_streaming)
                .setVisibility(NotificationCompat.VISIBILITY_PUBLIC)
                .build();
        getNotificationManager().notify(NOTIFICATION_ID, notification);
    }

    private NotificationManagerCompat getNotificationManager() {
        return NotificationManagerCompat.from(this);
    }

    private Notification createNotificationStarting() {
        return new NotificationCompat.Builder(this, CHANNEL_ID)
                .addAction(createStopAction())
                .setContentTitle(getString(R.string.app_name))
                .setContentText(getText(R.string.notification_starting))
                .setSmallIcon(R.drawable.voxmic_streaming)
                .setVisibility(NotificationCompat.VISIBILITY_PUBLIC)
                .build();
    }

    private Intent createStopIntent() {
        return new Intent(this, RecordService.class).setAction(ACTION_STOP);
    }

    private NotificationCompat.Action createStopAction() {
        Intent stopIntent = createStopIntent();
        int flags = PendingIntent.FLAG_UPDATE_CURRENT;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
            flags |= PendingIntent.FLAG_IMMUTABLE;
        }
        PendingIntent stopPendingIntent = PendingIntent.getService(this, 0, stopIntent, flags);
        return new NotificationCompat.Action.Builder(0,
                getString(R.string.action_stop), stopPendingIntent).build();
    }
}
