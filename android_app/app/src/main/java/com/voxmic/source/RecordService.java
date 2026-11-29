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
import android.media.AudioFormat;
import android.media.AudioRecord;
import android.media.MediaRecorder;
import android.media.audiofx.AcousticEchoCanceler;
import android.media.audiofx.AutomaticGainControl;
import android.media.audiofx.NoiseSuppressor;
import android.os.Build;
import android.os.IBinder;
import android.util.Log;

import androidx.core.app.NotificationCompat;
import androidx.core.app.NotificationManagerCompat;
import androidx.core.content.ContextCompat;

public class RecordService extends Service {
    private static final String ACTION_RECORD = "com.voxmic.source.RECORD";
    private static final String ACTION_STOP = "com.voxmic.source.STOP";
    private static final String EXTRA_NS = "ns_enabled";
    private static final String EXTRA_AEC = "aec_enabled";
    private static final String EXTRA_AGC = "agc_enabled";
    private static final String PREFS_NAME = "voxmic_prefs";

    private static final String CHANNEL_ID = "voxmicsource";
    private static final int NOTIFICATION_ID = 1;

    private static final int SAMPLE_RATE = 48000;
    private static final int CHANNEL_CONFIG = AudioFormat.CHANNEL_IN_MONO;
    private static final int AUDIO_ENCODING = AudioFormat.ENCODING_PCM_16BIT;

    private final Object mAudioLock = new Object();
    private Thread recorderThread;
    private NoiseSuppressor mNoiseSuppressor;
    private AcousticEchoCanceler mAec;
    private AutomaticGainControl mAgc;

    private volatile boolean mNsEnabled = true;
    private volatile boolean mAecEnabled = true;
    private volatile boolean mAgcEnabled = true;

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
        Notification notification = createNotificationStarting();
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            NotificationChannel channel = new NotificationChannel(CHANNEL_ID,
                    getString(R.string.app_name), NotificationManager.IMPORTANCE_LOW);
            getNotificationManager().createNotificationChannel(channel);
        }
        startForegroundCompat(notification);
    }

    private void startForegroundCompat(Notification notification) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            int fgsType = hasRecordAudioPermission()
                    ? ServiceInfo.FOREGROUND_SERVICE_TYPE_MICROPHONE
                    : ServiceInfo.FOREGROUND_SERVICE_TYPE_NONE;
            try {
                startForeground(NOTIFICATION_ID, notification, fgsType);
            } catch (SecurityException e) {
                Log.w(App.TAG, "startForeground with microphone type denied, falling back", e);
                startForeground(NOTIFICATION_ID, notification);
            }
        } else if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            startForeground(NOTIFICATION_ID, notification,
                    ServiceInfo.FOREGROUND_SERVICE_TYPE_NONE);
        } else {
            startForeground(NOTIFICATION_ID, notification);
        }
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent != null && ACTION_STOP.equals(intent.getAction())) {
            Log.i(App.TAG, "Received ACTION_STOP");
            stopSelf();
            return START_NOT_STICKY;
        }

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

        if (!hasRecordAudioPermission()) {
            Log.w(App.TAG, "RECORD_AUDIO permission missing, launching MainActivity");
            Intent permIntent = new Intent(this, MainActivity.class)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                    .putExtra(EXTRA_NS, ns)
                    .putExtra(EXTRA_AEC, aec)
                    .putExtra(EXTRA_AGC, agc);
            try {
                startActivity(permIntent);
            } catch (Exception e) {
                Log.e(App.TAG, "Failed to launch MainActivity for permission", e);
            }
            stopSelf();
            return START_NOT_STICKY;
        }

        if (recorderThread != null && recorderThread.isAlive()) {
            if (ns == mNsEnabled && aec == mAecEnabled && agc == mAgcEnabled) {
                return START_STICKY;
            }
            Log.i(App.TAG, "Audio effect settings changed, restarting RecordThread");
            stopRecorderThread();
        }

        mNsEnabled = ns;
        mAecEnabled = aec;
        mAgcEnabled = agc;

        recorderThread = new RecordThread(this);
        recorderThread.start();
        return START_STICKY;
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    protected AudioRecord createRecorder() {
        synchronized (mAudioLock) {
            releaseAudioEffectsLocked();

            int sampleRate = SAMPLE_RATE;
            int minBufSize = AudioRecord.getMinBufferSize(
                    sampleRate, CHANNEL_CONFIG, AUDIO_ENCODING);
            if (minBufSize <= 0) {
                Log.w(App.TAG, "getMinBufferSize failed for 48000Hz, trying 44100Hz");
                sampleRate = 44100;
                minBufSize = AudioRecord.getMinBufferSize(
                        sampleRate, CHANNEL_CONFIG, AUDIO_ENCODING);
            }
            if (minBufSize <= 0) {
                Log.e(App.TAG, "getMinBufferSize failed: " + minBufSize);
                return null;
            }

            AudioRecord recorder;
            try {
                recorder = new AudioRecord(
                        MediaRecorder.AudioSource.DEFAULT,
                        sampleRate,
                        CHANNEL_CONFIG,
                        AUDIO_ENCODING,
                        minBufSize);
            } catch (IllegalArgumentException | SecurityException e) {
                Log.e(App.TAG, "AudioRecord constructor failed", e);
                return null;
            }

            if (recorder.getState() != AudioRecord.STATE_INITIALIZED) {
                Log.e(App.TAG, "AudioRecord STATE_INITIALIZED failed");
                recorder.release();
                return null;
            }

            int sessionId = recorder.getAudioSessionId();
            if (NoiseSuppressor.isAvailable() && mNsEnabled) {
                mNoiseSuppressor = NoiseSuppressor.create(sessionId);
                if (mNoiseSuppressor != null) {
                    mNoiseSuppressor.setEnabled(true);
                    Log.i(App.TAG, "NoiseSuppressor enabled");
                }
            }
            if (AcousticEchoCanceler.isAvailable() && mAecEnabled) {
                mAec = AcousticEchoCanceler.create(sessionId);
                if (mAec != null) {
                    mAec.setEnabled(true);
                    Log.i(App.TAG, "AcousticEchoCanceler enabled");
                }
            }
            if (AutomaticGainControl.isAvailable() && mAgcEnabled) {
                mAgc = AutomaticGainControl.create(sessionId);
                if (mAgc != null) {
                    mAgc.setEnabled(true);
                    Log.i(App.TAG, "AutomaticGainControl enabled");
                }
            }

            return recorder;
        }
    }

    protected void releaseAudioEffects() {
        synchronized (mAudioLock) {
            releaseAudioEffectsLocked();
        }
    }

    private void releaseAudioEffectsLocked() {
        if (mNoiseSuppressor != null) {
            try { mNoiseSuppressor.release(); } catch (Exception ignored) {}
            mNoiseSuppressor = null;
        }
        if (mAec != null) {
            try { mAec.release(); } catch (Exception ignored) {}
            mAec = null;
        }
        if (mAgc != null) {
            try { mAgc.release(); } catch (Exception ignored) {}
            mAgc = null;
        }
    }

    private void stopRecorderThread() {
        if (recorderThread != null) {
            recorderThread.interrupt();
            try {
                recorderThread.join(2000);
            } catch (InterruptedException e) {
                Log.e(App.TAG, "RecordThread.join", e);
                Thread.currentThread().interrupt();
            }
            recorderThread = null;
        }
    }

    @Override
    public void onDestroy() {
        stopRecorderThread();
        releaseAudioEffects();
        stopForeground(true);
        super.onDestroy();
    }

    protected void showNotificationListening() {
        Notification notification = new NotificationCompat.Builder(this, CHANNEL_ID)
                .addAction(createStopAction())
                .setContentTitle(getString(R.string.app_name))
                .setContentText(getText(R.string.notification_waiting))
                .setSmallIcon(R.drawable.voxmic_streaming)
                .setVisibility(NotificationCompat.VISIBILITY_PUBLIC)
                .build();
        getNotificationManager().notify(NOTIFICATION_ID, notification);
    }

    protected void showNotificationEstablished() {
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
