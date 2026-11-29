package com.voxmic.source;

import android.media.AudioFormat;
import android.media.AudioRecord;
import android.media.MediaRecorder;
import android.media.audiofx.AcousticEchoCanceler;
import android.media.audiofx.AutomaticGainControl;
import android.media.audiofx.NoiseSuppressor;
import android.net.LocalServerSocket;
import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import android.os.Build;
import android.os.SystemClock;
import android.system.Os;
import android.util.Log;

import java.io.IOException;
import java.util.Locale;

public class RecordThread extends Thread {
    private static final int SAMPLE_RATE = 48000;
    private static final int CHANNEL_CONFIG = AudioFormat.CHANNEL_IN_MONO;
    private static final int AUDIO_ENCODING = AudioFormat.ENCODING_PCM_16BIT;
    private static final String SOCKET_NAME = "voxmicsource";
    private static final int BIND_MAX_ATTEMPTS = 10;
    private static final long BIND_RETRY_DELAY_MS = 300;
    private static final int RECORDER_MAX_ATTEMPTS = 4;
    private static final long RECORDER_RETRY_BASE_MS = 250;

    private final RecordService service;
    private final boolean mNsEnabled;
    private final boolean mAecEnabled;
    private final boolean mAgcEnabled;
    private volatile LocalServerSocket serverSocket;
    private volatile LocalSocket clientSocket;
    private AudioRecord recorder;
    private NoiseSuppressor mNoiseSuppressor;
    private AcousticEchoCanceler mAec;
    private AutomaticGainControl mAgc;
    private long mBlockCount = 0;
    private long mDiagSamples = 0;
    private double mDiagSquareSum = 0.0;
    private long mDiagZeroSamples = 0;
    private int mDiagPeak = 0;

    RecordThread(RecordService service, boolean ns, boolean aec, boolean agc) {
        this.service = service;
        mNsEnabled = ns;
        mAecEnabled = aec;
        mAgcEnabled = agc;
    }

    boolean isListening() {
        return serverSocket != null && !isInterrupted();
    }

    private boolean sleepInterruptibly(long ms) {
        try {
            Thread.sleep(ms);
            return true;
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            return false;
        }
    }

    private LocalServerSocket bindServerSocketWithRetry() {
        for (int attempt = 1; attempt <= BIND_MAX_ATTEMPTS; attempt++) {
            if (isInterrupted()) return null;
            try {
                return new LocalServerSocket(SOCKET_NAME);
            } catch (IOException e) {
                Log.e(App.TAG, "LocalServerSocket (bind attempt " + attempt + ")", e);
                if (attempt == BIND_MAX_ATTEMPTS) return null;
                if (!sleepInterruptibly(BIND_RETRY_DELAY_MS)) return null;
            }
        }
        return null;
    }

    private boolean startRecorder() {
        for (int attempt = 1; attempt <= RECORDER_MAX_ATTEMPTS && !isInterrupted(); attempt++) {
            if (recorder == null) recorder = createRecorder();
            if (recorder != null) {
                try {
                    recorder.startRecording();
                    if (recorder.getRecordingState() == AudioRecord.RECORDSTATE_RECORDING) {
                        Log.i(App.TAG, "startRecording() OK on attempt " + attempt);
                        return true;
                    }
                    Log.w(App.TAG, "AudioRecord did not enter recording state");
                } catch (IllegalStateException | SecurityException e) {
                    Log.e(App.TAG, "startRecording() failed on attempt " + attempt, e);
                }
                discardRecorder();
            }
            if (attempt < RECORDER_MAX_ATTEMPTS &&
                    !sleepInterruptibly(RECORDER_RETRY_BASE_MS * attempt)) break;
        }
        return false;
    }

    private AudioRecord createRecorder() {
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

        try {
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
        } catch (RuntimeException e) {
            Log.w(App.TAG, "Android audio effects unavailable", e);
            releaseAudioEffects();
        }

        return recorder;
    }

    private void releaseAudioEffects() {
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

    private void stopRecorder() {
        if (recorder == null) return;
        try {
            if (recorder.getRecordingState() == AudioRecord.RECORDSTATE_RECORDING) {
                recorder.stop();
            }
        } catch (IllegalStateException e) {
            discardRecorder();
        }
    }

    private void discardRecorder() {
        releaseAudioEffects();
        if (recorder != null) {
            try { recorder.release(); } catch (RuntimeException ignored) {}
            recorder = null;
        }
    }

    private boolean readBlock(byte[] buffer) {
        int offset = 0;
        long deadline = SystemClock.elapsedRealtime() + 1500;
        while (offset < buffer.length && !isInterrupted()) {
            int count = Build.VERSION.SDK_INT >= Build.VERSION_CODES.M
                    ? recorder.read(buffer, offset, buffer.length - offset, AudioRecord.READ_NON_BLOCKING)
                    : recorder.read(buffer, offset, buffer.length - offset);
            if (count < 0) {
                Log.w(App.TAG, "AudioRecord.read error=" + count);
                return false;
            }
            if (count == 0) {
                if (SystemClock.elapsedRealtime() >= deadline) {
                    Log.w(App.TAG, "AudioRecord did not produce a block");
                    return false;
                }
                if (!sleepInterruptibly(2)) break;
            }
            offset += count;
        }
        return offset == buffer.length;
    }

    @Override
    public void run() {
        try {
            serverSocket = bindServerSocketWithRetry();
            if (serverSocket == null) return;

            byte[] buffer = new byte[960];
            if (!isInterrupted()) recorder = createRecorder();
            while (!isInterrupted()) {
                service.updateRecorderNotification(this, false);
                mBlockCount = 0;
                resetAudioDiagnostics();
                try (LocalSocket socket = serverSocket.accept()) {
                    clientSocket = socket;
                    if (isInterrupted()) break;
                    Log.i(App.TAG, "accept() returned, client connected");
                    if (!startRecorder()) {
                        Log.e(App.TAG, "Could not acquire AudioRecord for client session");
                        continue;
                    }

                    service.updateRecorderNotification(this, true);
                    while (!isInterrupted()) {
                        if (!readBlock(buffer)) {
                            if (!isInterrupted()) discardRecorder();
                            break;
                        }
                        accumulateAudioDiagnostics(buffer, buffer.length);
                        socket.getOutputStream().write(buffer);
                        mBlockCount++;
                        if (mBlockCount % 100 == 0) logAudioDiagnostics("periodic");
                    }
                } catch (IOException e) {
                    if (isInterrupted()) break;
                    if (clientSocket == null) {
                        Log.e(App.TAG, "LocalServerSocket accept failed", e);
                        break;
                    }
                    Log.d(App.TAG, "Client disconnected", e);
                } finally {
                    clientSocket = null;
                    stopRecorder();
                    logAudioDiagnostics("final");
                    Log.i(App.TAG, "connection closed, blocks sent=" + mBlockCount);
                }
            }
        } finally {
            discardRecorder();
            LocalServerSocket ss = serverSocket;
            serverSocket = null;
            if (ss != null) {
                try { ss.close(); } catch (IOException e) {
                    Log.e(App.TAG, "LocalServerSocket close failed", e);
                }
            }
            service.recorderFinished(this);
        }
    }

    private void resetAudioDiagnostics() {
        mDiagSamples = 0;
        mDiagSquareSum = 0.0;
        mDiagZeroSamples = 0;
        mDiagPeak = 0;
    }

    private void accumulateAudioDiagnostics(byte[] data, int length) {
        int alignedLength = length & ~1;
        for (int i = 0; i < alignedLength; i += 2) {
            int sample = (short) ((data[i] & 0xff) | (data[i + 1] << 8));
            int magnitude = Math.abs(sample);
            if (magnitude > mDiagPeak) mDiagPeak = magnitude;
            if (sample == 0) mDiagZeroSamples++;
            mDiagSquareSum += (double) sample * (double) sample;
            mDiagSamples++;
        }
    }

    private void logAudioDiagnostics(String reason) {
        if (mDiagSamples == 0) return;
        double rms = Math.sqrt(mDiagSquareSum / (double) mDiagSamples);
        double rmsDbfs = rms > 0.0 ? 20.0 * Math.log10(rms / 32768.0) : -120.0;
        double peakDbfs = mDiagPeak > 0
                ? 20.0 * Math.log10((double) mDiagPeak / 32768.0) : -120.0;
        double zeroRatio = (double) mDiagZeroSamples / (double) mDiagSamples;
        Log.i(App.TAG, String.format(Locale.US,
                "audio %s blocks=%d rms=%.1fdBFS peak=%.1fdBFS zero=%.4f",
                reason, mBlockCount, rmsDbfs, peakDbfs, zeroRatio));
        resetAudioDiagnostics();
    }

    @Override
    public void interrupt() {
        super.interrupt();
        LocalSocket client = clientSocket;
        if (client != null) {
            // Closing a descriptor alone may leave a concurrent socket write blocked.
            try { client.shutdownOutput(); } catch (IOException ignored) {}
            try { client.close(); } catch (IOException ignored) {}
        }

        LocalServerSocket ss = serverSocket;
        if (ss == null) return;
        if (Build.VERSION.SDK_INT >= 21) {
            try {
                Os.shutdown(ss.getFileDescriptor(), 0);
            } catch (Exception e) {
                Log.e(App.TAG, "os.shutdown", e);
                try { ss.close(); } catch (IOException ignored) {}
            }
        } else {
            try (LocalSocket socket = new LocalSocket()) {
                socket.connect(new LocalSocketAddress(SOCKET_NAME));
            } catch (IOException e) {
                Log.e(App.TAG, "LocalSocket (connect back)", e);
            }
        }
    }
}
