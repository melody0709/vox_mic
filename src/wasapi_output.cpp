#include "wasapi_output.h"
#include "device_enum.h"
#include "runtime_paths.h"
#include "runtime_log.h"
#include <functiondiscoverykeys_devpkey.h>
#include <comdef.h>
#include <cstdio>
#include <cstring>
#include <atomic>
#include <limits>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "mmdevapi.lib")

#include "app_state.h"

WASAPIOutput::WASAPIOutput() {}

WASAPIOutput::~WASAPIOutput() {
    stop();
    releaseAudioResources();
    if (m_comInitialized) {
        CoUninitialize();
        m_comInitialized = false;
    }
}

void WASAPIOutput::releaseAudioResources() {
    if (m_hEvent) { CloseHandle(m_hEvent); m_hEvent = nullptr; }
    if (m_pWaveFormat) { CoTaskMemFree(m_pWaveFormat); m_pWaveFormat = nullptr; }
    if (m_pRenderClient) { m_pRenderClient->Release(); m_pRenderClient = nullptr; }
    if (m_pAudioClient) { m_pAudioClient->Release(); m_pAudioClient = nullptr; }
    if (m_pDevice) { m_pDevice->Release(); m_pDevice = nullptr; }
    if (m_pEnumerator) { m_pEnumerator->Release(); m_pEnumerator = nullptr; }
}

bool WASAPIOutput::initCOM() {
    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
        voxlog::log("[WASAPI] COM init failed: 0x%08lx", hr);
        return false;
    }
    if (SUCCEEDED(hr)) m_comInitialized = true;
    return true;
}

bool WASAPIOutput::reinitAudioEndpoint() {
    releaseAudioResources();
    if (!initDeviceEnumerator()) return false;
    if (!findAndInitDevice()) { releaseAudioResources(); return false; }
    if (!initAudioClient(m_pDevice)) { releaseAudioResources(); return false; }
    if (!initRenderClient()) { releaseAudioResources(); return false; }

    m_deviceSampleRate = m_pWaveFormat->nSamplesPerSec;
    m_deviceChannels = m_pWaveFormat->nChannels;
    m_deviceBits = m_pWaveFormat->wBitsPerSample;
    m_resampleRatio = (double)SAMPLE_RATE / (double)m_deviceSampleRate;
    return true;
}

bool WASAPIOutput::initDeviceEnumerator() {
    HRESULT hr = CoCreateInstance(
        __uuidof(MMDeviceEnumerator), NULL, CLSCTX_ALL,
        __uuidof(IMMDeviceEnumerator), (void**)&m_pEnumerator);
    if (FAILED(hr)) {
        voxlog::log("[WASAPI] CoCreateInstance failed: 0x%08lx", hr);
        return false;
    }
    return true;
}

bool WASAPIOutput::findAndInitDevice() {
    m_pDevice = findVBCableDevice(m_pEnumerator);
    if (!m_pDevice) {
        voxlog::log("[WASAPI] WARNING: VB-CABLE not found, falling back to default render device");
        m_pDevice = getDefaultRenderDevice(m_pEnumerator);
    }
    return m_pDevice != nullptr;
}

bool WASAPIOutput::initAudioClient(IMMDevice* pDevice) {
    HRESULT hr = pDevice->Activate(
        __uuidof(IAudioClient), CLSCTX_ALL, NULL, (void**)&m_pAudioClient);
    if (FAILED(hr)) {
        voxlog::log("[WASAPI] Activate failed: 0x%08lx", hr);
        return false;
    }

    // Get mix format and use it directly
    hr = m_pAudioClient->GetMixFormat(&m_pWaveFormat);
    if (FAILED(hr)) {
        voxlog::log("[WASAPI] GetMixFormat failed: 0x%08lx", hr);
        return false;
    }

    voxlog::log("[WASAPI] Device format: %u Hz, %u ch, %u bits",
        m_pWaveFormat->nSamplesPerSec, m_pWaveFormat->nChannels, m_pWaveFormat->wBitsPerSample);

    REFERENCE_TIME hnsBufferDuration = 100000; // 10ms
    hr = m_pAudioClient->Initialize(
        AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, hnsBufferDuration, 0, m_pWaveFormat, NULL);
    if (FAILED(hr)) {
        voxlog::log("[WASAPI] Initialize failed: 0x%08lx", hr);
        return false;
    }

    m_hEvent = CreateEventEx(NULL, NULL, 0, EVENT_ALL_ACCESS);
    if (!m_hEvent) {
        voxlog::log("[WASAPI] CreateEvent failed (err=%lu)", GetLastError());
        return false;
    }
    hr = m_pAudioClient->SetEventHandle(m_hEvent);
    if (FAILED(hr)) {
        voxlog::log("[WASAPI] SetEventHandle failed: 0x%08lx", hr);
        return false;
    }

    hr = m_pAudioClient->GetBufferSize(&m_bufferFrameCount);
    if (FAILED(hr)) {
        voxlog::log("[WASAPI] GetBufferSize failed: 0x%08lx", hr);
        return false;
    }

    voxlog::log("[WASAPI] Buffer: %u frames (%.1f ms)",
        m_bufferFrameCount, (float)m_bufferFrameCount / m_pWaveFormat->nSamplesPerSec * 1000.0f);
    return true;
}

bool WASAPIOutput::initRenderClient() {
    HRESULT hr = m_pAudioClient->GetService(
        __uuidof(IAudioRenderClient), (void**)&m_pRenderClient);
    if (FAILED(hr)) {
        voxlog::log("[WASAPI] GetService(IAudioRenderClient) failed: 0x%08lx", hr);
        return false;
    }
    return true;
}

bool WASAPIOutput::init(bool listDevicesOnly) {
    if (!initCOM()) return false;
    if (!initDeviceEnumerator()) return false;
    if (listDevicesOnly) { listAudioDevices(m_pEnumerator); return true; }
    if (!findAndInitDevice()) return false;
    if (!initAudioClient(m_pDevice)) return false;
    if (!initRenderClient()) return false;

    m_deviceSampleRate = m_pWaveFormat->nSamplesPerSec;
    m_deviceChannels = m_pWaveFormat->nChannels;
    m_deviceBits = m_pWaveFormat->wBitsPerSample;
    m_resampleRatio = (double)SAMPLE_RATE / (double)m_deviceSampleRate;

    voxlog::log("[WASAPI] Resample: %dHz -> %uHz (ratio=%.4f)",
        SAMPLE_RATE, m_deviceSampleRate, m_resampleRatio);

    const std::wstring executableDir = runtime_paths::ExecutableDir();
    const std::wstring modelPath = executableDir + L"\\models\\dpdfnet2_48khz_hr.onnx";
    m_pipelineReady = m_pipeline.init(static_cast<float>(SAMPLE_RATE),
        executableDir, modelPath);
    if (!m_pipelineReady) {
        voxlog::log("[WASAPI] ERROR: DSP pipeline initialization failed");
        return false;
    }
    return true;
}

void WASAPIOutput::renderThread() {
    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool threadOwnsCom = SUCCEEDED(comHr);

    int16_t monoBuffer[FRAMES_PER_BLOCK];
    float floatBuf[FRAMES_PER_BLOCK];
    LARGE_INTEGER qpcFreq;
    QueryPerformanceFrequency(&qpcFreq);
    double localProcUsEma = 0;
    size_t procCount = 0;

    auto sleepCancelable = [&](int totalMs) {
        for (int elapsed = 0; elapsed < totalMs && m_running.load(std::memory_order_relaxed); elapsed += 50) {
            Sleep(50);
        }
    };

    bool recovering = false;
    uint32_t recoverFailures = 0;

    while (m_running.load(std::memory_order_relaxed)) {
        if (!m_pAudioClient || !m_pRenderClient || !m_hEvent) {
            if (!reinitAudioEndpoint()) {
                renderStallScore.store(3, std::memory_order_release);
                if (recoverFailures == 0 || (recoverFailures % 10) == 0) {
                    voxlog::log("[WASAPI] Endpoint recovery attempt %u failed, retrying",
                        recoverFailures + 1);
                }
                ++recoverFailures;
                sleepCancelable(500);
                continue;
            }
            m_ringBuffer.discard((std::numeric_limits<size_t>::max)());
            g_appState.denoiseResetEpoch.fetch_add(1, std::memory_order_acq_rel);
            voxlog::log("[WASAPI] Endpoint recovered: %u Hz, %u ch, %u bits",
                m_deviceSampleRate, m_deviceChannels, m_deviceBits);
            recovering = false;
            recoverFailures = 0;
        }

        const UINT32 outFrames = (UINT32)((uint64_t)FRAMES_PER_BLOCK * m_deviceSampleRate / SAMPLE_RATE);
        const UINT32 outBytesPerFrame = m_deviceChannels * (m_deviceBits / 8);
        const UINT32 outBlockSize = outFrames * outBytesPerFrame;
        const bool isFloat = (m_deviceBits == 32);

        voxlog::log("[WASAPI] Render started (%d -> %u frames, event-driven)", FRAMES_PER_BLOCK, outFrames);

        {
            UINT32 framesRemaining = m_bufferFrameCount;
            while (framesRemaining > 0) {
                UINT32 fillFrames = (framesRemaining < outFrames) ? framesRemaining : outFrames;
                UINT32 fillBytes = fillFrames * outBytesPerFrame;
                BYTE* pData = nullptr;
                HRESULT hr = m_pRenderClient->GetBuffer(fillFrames, &pData);
                if (FAILED(hr)) break;
                memset(pData, 0, fillBytes);
                m_pRenderClient->ReleaseBuffer(fillFrames, 0);
                framesRemaining -= fillFrames;
            }
        }

        HRESULT hr = m_pAudioClient->Start();
        if (FAILED(hr)) {
            voxlog::log("[WASAPI] AudioClient->Start failed: 0x%08lx; will reinitialize", hr);
            renderStallScore.store(3, std::memory_order_release);
            releaseAudioResources();
            recovering = true;
            sleepCancelable(500);
            continue;
        }

        renderStallScore.store(0, std::memory_order_release);
        bool endpointFailed = false;
        HRESULT failureHr = S_OK;

        while (m_running.load(std::memory_order_relaxed)) {
            DWORD waitResult = WaitForSingleObject(m_hEvent, 2000);
            if (waitResult == WAIT_FAILED) {
                endpointFailed = true;
                failureHr = HRESULT_FROM_WIN32(GetLastError());
                break;
            }
            if (waitResult != WAIT_OBJECT_0) {
                int sc = renderStallScore.load(std::memory_order_relaxed);
                if (sc < 3) {
                    ++sc;
                    renderStallScore.store(sc, std::memory_order_release);
                }
                if (!m_running.load(std::memory_order_relaxed)) break;
                if (sc >= 3) {
                    endpointFailed = true;
                    failureHr = HRESULT_FROM_WIN32(WAIT_TIMEOUT);
                    break;
                }
                continue;
            }
            renderStallScore.store(0, std::memory_order_relaxed);

            float gain = g_appState.gain.load(std::memory_order_relaxed);

            UINT32 padding = 0;
            hr = m_pAudioClient->GetCurrentPadding(&padding);
            if (FAILED(hr)) {
                endpointFailed = true;
                failureHr = hr;
                break;
            }

            UINT32 avail = m_bufferFrameCount - padding;

            while (avail >= outFrames && m_running.load(std::memory_order_relaxed)) {
                BYTE* pData = nullptr;
                hr = m_pRenderClient->GetBuffer(outFrames, &pData);
                if (FAILED(hr)) {
                    endpointFailed = true;
                    failureHr = hr;
                    break;
                }

                LARGE_INTEGER t1;
                QueryPerformanceCounter(&t1);

                if (m_ringBuffer.pop((uint8_t*)monoBuffer, BLOCK_SIZE)) {
                    for (int i = 0; i < FRAMES_PER_BLOCK; i++)
                        floatBuf[i] = (float)monoBuffer[i] / 32768.0f;

                    m_pipeline.process(floatBuf, (float)SAMPLE_RATE);

                    float blockPeak = 0.0f;
                    if (isFloat) {
                        float* out = (float*)pData;
                        for (UINT32 i = 0; i < outFrames; i++) {
                            double srcPos = (double)i * m_resampleRatio;
                            UINT32 idx = (UINT32)srcPos;
                            double frac = srcPos - idx;
                            float s;
                            if (idx + 1 < FRAMES_PER_BLOCK)
                                s = (float)((1.0 - frac) * floatBuf[idx] + frac * floatBuf[idx + 1]);
                            else if (idx < FRAMES_PER_BLOCK)
                                s = floatBuf[idx];
                            else
                                s = 0.0f;
                            const float v = s * gain;
                            const float av = v < 0.0f ? -v : v;
                            if (av > blockPeak) blockPeak = av;
                            out[i * m_deviceChannels] = v;
                            if (m_deviceChannels > 1) out[i * m_deviceChannels + 1] = v;
                        }
                    } else {
                        int16_t* out = (int16_t*)pData;
                        for (UINT32 i = 0; i < outFrames; i++) {
                            double srcPos = (double)i * m_resampleRatio;
                            UINT32 idx = (UINT32)srcPos;
                            double frac = srcPos - idx;
                            double s;
                            if (idx + 1 < FRAMES_PER_BLOCK)
                                s = (1.0 - frac) * floatBuf[idx] + frac * floatBuf[idx + 1];
                            else if (idx < FRAMES_PER_BLOCK)
                                s = (double)floatBuf[idx];
                            else
                                s = 0.0;
                            const float v = static_cast<float>(s * gain);
                            const float av = v < 0.0f ? -v : v;
                            if (av > blockPeak) blockPeak = av;
                            s *= gain * 32767.0;
                            s = (s < -32768.0) ? -32768.0 : (s > 32767.0) ? 32767.0 : s;
                            int16_t sample = (int16_t)s;
                            out[i * m_deviceChannels] = sample;
                            if (m_deviceChannels > 1) out[i * m_deviceChannels + 1] = sample;
                        }
                    }
                    const uint32_t peakMilli = (blockPeak >= 9.999f)
                        ? 9999u
                        : static_cast<uint32_t>(blockPeak * 1000.0f);
                    uint32_t prevPeak = renderPeakMilli.load(std::memory_order_relaxed);
                    while (peakMilli > prevPeak &&
                           !renderPeakMilli.compare_exchange_weak(prevPeak, peakMilli, std::memory_order_relaxed)) {}
                } else {
                    memset(pData, 0, outBlockSize);
                    bool expectAudio = !g_appState.demandMode.load(std::memory_order_relaxed) ||
                                       g_appState.micRequested.load(std::memory_order_relaxed);
                    if (expectAudio) {
                        underruns.fetch_add(1, std::memory_order_relaxed);
                    } else {
                        idleSilenceBlocks.fetch_add(1, std::memory_order_relaxed);
                    }
                }

                hr = m_pRenderClient->ReleaseBuffer(outFrames, 0);
                if (FAILED(hr)) {
                    endpointFailed = true;
                    failureHr = hr;
                    break;
                }
                avail -= outFrames;

                LARGE_INTEGER t2;
                QueryPerformanceCounter(&t2);
                double procUs = (double)(t2.QuadPart - t1.QuadPart) * 1e6 / (double)qpcFreq.QuadPart;
                localProcUsEma = (localProcUsEma * 0.95) + (procUs * 0.05);
                procCount++;

                size_t q = m_ringBuffer.sizeBlocks(BLOCK_SIZE);
                double est = (double)q * 10.0 + localProcUsEma * 0.001 + 11.0;
                estLatencyMs.store(est, std::memory_order_relaxed);
                procUsEma.store(localProcUsEma, std::memory_order_relaxed);
            }

            if (endpointFailed) break;
        }

        if (m_pAudioClient) m_pAudioClient->Stop();
        if (endpointFailed && m_running.load(std::memory_order_relaxed)) {
            renderStallScore.store(3, std::memory_order_release);
            voxlog::log("[WASAPI] Render error hr=0x%08lx; reinitializing endpoint", failureHr);
            releaseAudioResources();
            m_ringBuffer.discard((std::numeric_limits<size_t>::max)());
            recovering = true;
            sleepCancelable(500);
            continue;
        }
        break;
    }

    (void)recovering;
    voxlog::log("[WASAPI] Audio render stopped");
    if (threadOwnsCom) CoUninitialize();
}

void WASAPIOutput::start() {
    if (m_running.load()) return;
    m_running.store(true);
    m_renderThread = std::thread(&WASAPIOutput::renderThread, this);
}

void WASAPIOutput::stop() {
    if (!m_running.load()) return;
    m_running.store(false);
    if (m_renderThread.joinable()) m_renderThread.join();
}
