package com.voxmic.source;

import android.media.AudioRecord;
import android.net.LocalServerSocket;
import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import android.os.Build;
import android.system.Os;
import android.util.Log;

import java.io.IOException;
import java.util.Locale;

public class RecordThread extends Thread {
    private static final String SOCKET_NAME = "voxmicsource";
    private static final int BIND_MAX_ATTEMPTS = 10;
    private static final long BIND_RETRY_DELAY_MS = 300;
    private static final int RECORDER_MAX_ATTEMPTS = 4;
    private static final long RECORDER_RETRY_BASE_MS = 250;

    private final RecordService service;
    private volatile LocalServerSocket serverSocket;
    private long mBlockCount = 0;
    private long mDiagSamples = 0;
    private double mDiagSquareSum = 0.0;
    private long mDiagZeroSamples = 0;
    private int mDiagPeak = 0;

    RecordThread(RecordService service) {
        this.service = service;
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
            if (Thread.currentThread().isInterrupted()) return null;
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

    private AudioRecord acquireAndStartRecorder() {
        for (int attempt = 1; attempt <= RECORDER_MAX_ATTEMPTS; attempt++) {
            if (Thread.currentThread().isInterrupted()) return null;

            AudioRecord recorder = service.createRecorder();
            if (recorder != null) {
                try {
                    recorder.startRecording();
                    if (recorder.getRecordingState() == AudioRecord.RECORDSTATE_RECORDING) {
                        Log.i(App.TAG, "startRecording() OK on attempt " + attempt
                                + ", state=" + recorder.getState());
                        return recorder;
                    }
                    Log.w(App.TAG, "AudioRecord not in RECORDSTATE_RECORDING after startRecording()");
                } catch (IllegalStateException | SecurityException e) {
                    Log.e(App.TAG, "startRecording() failed on attempt " + attempt, e);
                }
                releaseRecorder(recorder);
            }

            if (attempt < RECORDER_MAX_ATTEMPTS) {
                if (!sleepInterruptibly(RECORDER_RETRY_BASE_MS * attempt)) return null;
            }
        }
        return null;
    }

    private void releaseRecorder(AudioRecord recorder) {
        if (recorder != null) {
            try {
                if (recorder.getRecordingState() == AudioRecord.RECORDSTATE_RECORDING) {
                    recorder.stop();
                }
            } catch (Exception ignored) {}
            try {
                recorder.release();
            } catch (Exception ignored) {}
        }
        service.releaseAudioEffects();
    }

    @Override
    public void run() {
        serverSocket = bindServerSocketWithRetry();
        if (serverSocket == null) {
            Log.e(App.TAG, "Giving up LocalServerSocket bind");
            if (!Thread.currentThread().isInterrupted()) {
                service.stopSelf();
            }
            return;
        }

        final int BLOCK_SIZE = 960;
        byte[] buf = new byte[BLOCK_SIZE];

        while (!Thread.currentThread().isInterrupted()) {
            service.showNotificationListening();

            AudioRecord recorder = null;
            try (LocalSocket socket = serverSocket.accept()) {
                if (Thread.currentThread().isInterrupted()) break;
                Log.i(App.TAG, "accept() returned, client connected");

                recorder = acquireAndStartRecorder();
                if (recorder == null) {
                    Log.e(App.TAG, "Could not acquire AudioRecord for client session");
                    continue;
                }

                service.showNotificationEstablished();
                mBlockCount = 0;
                resetAudioDiagnostics();

                while (!Thread.currentThread().isInterrupted()) {
                    int totalRead = 0;
                    boolean readError = false;
                    while (totalRead < BLOCK_SIZE) {
                        int r = recorder.read(buf, totalRead, BLOCK_SIZE - totalRead);
                        if (r < 0) {
                            Log.w(App.TAG, "AudioRecord.read error=" + r);
                            readError = true;
                            break;
                        }
                        totalRead += r;
                    }
                    if (readError || totalRead <= 0) break;
                    accumulateAudioDiagnostics(buf, totalRead);
                    socket.getOutputStream().write(buf, 0, totalRead);

                    mBlockCount++;
                    if (mBlockCount % 100 == 0) {
                        logAudioDiagnostics("periodic");
                    }
                }
            } catch (IOException e) {
                if (!Thread.currentThread().isInterrupted()) {
                    Log.e(App.TAG, "LocalSocket", e);
                }
            } finally {
                releaseRecorder(recorder);
                logAudioDiagnostics("final");
                Log.i(App.TAG, "connection closed, blocks sent=" + mBlockCount);
            }
        }

        try {
            if (serverSocket != null) serverSocket.close();
        } catch (IOException e) {
            Log.e(App.TAG, "LocalServerSocket (close)", e);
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
