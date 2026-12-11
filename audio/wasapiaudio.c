/*
 * QEMU Windows Audio Session API output driver
 */

#define COBJMACROS

#include "qemu/osdep.h"
#include "qemu-common.h"
#include "audio.h"

#define AUDIO_CAP "wasapi"
#include "audio_int.h"

#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>

static const GUID wasapi_clsid_device_enumerator = {
    0xbcde0395, 0xe52f, 0x467c,
    { 0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e }
};
static const GUID wasapi_iid_device_enumerator = {
    0xa95664d2, 0x9614, 0x4f35,
    { 0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6 }
};
static const GUID wasapi_iid_audio_client = {
    0x1cb9ad4c, 0xdbfa, 0x4c32,
    { 0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2 }
};
static const GUID wasapi_iid_audio_client3 = {
    0x7ed4ee07, 0x8e67, 0x4cd4,
    { 0x8c, 0x1a, 0x2b, 0x7a, 0x59, 0x87, 0xad, 0x42 }
};
static const GUID wasapi_iid_render_client = {
    0xf294acfc, 0x3146, 0x4483,
    { 0xa7, 0xbf, 0xad, 0xdc, 0xa7, 0xc2, 0x60, 0xe2 }
};
static const GUID wasapi_iid_notification_client = {
    0x7991eec9, 0x7e89, 0x4d85,
    { 0x83, 0x90, 0x6c, 0x70, 0x3c, 0xec, 0x60, 0xc0 }
};
extern struct audio_driver dsound_audio_driver;

typedef struct WasapiState {
    void *dsound_opaque;
} WasapiState;

typedef HANDLE (WINAPI *WasapiAvSetMmThreadCharacteristicsW)(
    LPCWSTR task_name, LPDWORD task_index);
typedef BOOL (WINAPI *WasapiAvRevertMmThreadCharacteristics)(
    HANDLE avrt_handle);

/* Capacity for scheduler stalls; steady-state padding is credit-limited. */
#define WASAPI_BUFFER_PERIODS 5

typedef struct WasapiWorker {
    HWVoiceOut *hw;
    LONG references;
    LONG notification_references;
    IMMNotificationClient notification_client;
    IMMDeviceEnumerator *enumerator;
    IMMDevice *device;
    IAudioClient *client;
    IAudioClient3 *client3;
    IAudioRenderClient *render;
    HANDLE ready_event;
    HANDLE start_event;
    HANDLE sample_ready_event;
    HANDLE device_change_event;
    HANDLE stop_event;
    HRESULT ready_hr;
    int requested_channels;
    UINT32 sample_rate;
    UINT32 channels;
    UINT32 block_align;
    UINT32 buffer_frames;
    UINT32 period_frames;
    UINT32 start_threshold_frames;
    UINT32 staging_credit_limit_frames;
    CRITICAL_SECTION lock;
    int lock_initialized;
    int live;
    UINT32 staging_copy_credit_frames;
    int active;
    int output_start_pending;
    int output_drain_pending;
    int backend_drain_pending;
    int backend_drain_complete;
    int backend_unavailable;
    int notification_registered;
    int suspended;
    int resume_pending;
    int fade_in_pending;
    struct st_sample *staging_buffer;
    UINT32 staging_capacity_frames;
    UINT32 staging_read_frame;
    UINT32 staging_live_frames;
    int16_t *tail_buffer;
    UINT32 tail_capacity_frames;
    UINT32 tail_read_frame;
    UINT32 tail_live_frames;
    int have_last_sample;
    int16_t last_sample[2];
} WasapiWorker;

typedef struct WasapiVoiceOut {
    HWVoiceOut hw;
    WasapiWorker *worker;
    HANDLE thread;
} WasapiVoiceOut;

static HRESULT STDMETHODCALLTYPE wasapi_notification_query_interface(
    IMMNotificationClient *client, REFIID iid, void **object)
{
    WasapiWorker *wasapi = CONTAINING_RECORD(
        client, WasapiWorker, notification_client);

    if (!object) {
        return E_POINTER;
    }
    if (!IsEqualIID(iid, &IID_IUnknown) &&
        !IsEqualIID(iid, &wasapi_iid_notification_client)) {
        *object = NULL;
        return E_NOINTERFACE;
    }
    *object = client;
    InterlockedIncrement(&wasapi->notification_references);
    return S_OK;
}

static ULONG STDMETHODCALLTYPE wasapi_notification_add_ref(
    IMMNotificationClient *client)
{
    WasapiWorker *wasapi = CONTAINING_RECORD(
        client, WasapiWorker, notification_client);

    return (ULONG)InterlockedIncrement(
        &wasapi->notification_references);
}

static ULONG STDMETHODCALLTYPE wasapi_notification_release(
    IMMNotificationClient *client)
{
    WasapiWorker *wasapi = CONTAINING_RECORD(
        client, WasapiWorker, notification_client);

    return (ULONG)InterlockedDecrement(
        &wasapi->notification_references);
}

static HRESULT STDMETHODCALLTYPE wasapi_device_state_changed(
    IMMNotificationClient *client, LPCWSTR device_id, DWORD new_state)
{
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE wasapi_device_added(
    IMMNotificationClient *client, LPCWSTR device_id)
{
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE wasapi_device_removed(
    IMMNotificationClient *client, LPCWSTR device_id)
{
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE wasapi_default_device_changed(
    IMMNotificationClient *client, EDataFlow flow, ERole role,
    LPCWSTR default_device_id)
{
    WasapiWorker *wasapi = CONTAINING_RECORD(
        client, WasapiWorker, notification_client);

    if (flow == eRender && role == eConsole) {
        SetEvent(wasapi->device_change_event);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE wasapi_property_value_changed(
    IMMNotificationClient *client, LPCWSTR device_id,
    const PROPERTYKEY key)
{
    return S_OK;
}

static const IMMNotificationClientVtbl wasapi_notification_vtbl = {
    wasapi_notification_query_interface,
    wasapi_notification_add_ref,
    wasapi_notification_release,
    wasapi_device_state_changed,
    wasapi_device_added,
    wasapi_device_removed,
    wasapi_default_device_changed,
    wasapi_property_value_changed,
};

static void wasapi_log_hresult(const char *operation, HRESULT hr)
{
    AUD_log(AUDIO_CAP, "%s failed status=0x%08lx\n",
            operation, (unsigned long)hr);
}

static void wasapi_worker_release_client(WasapiWorker *wasapi)
{
    if (wasapi->client) {
        IAudioClient_Stop(wasapi->client);
    }
    if (wasapi->render) {
        IAudioRenderClient_Release(wasapi->render);
        wasapi->render = NULL;
    }
    if (wasapi->client3) {
        IAudioClient3_Release(wasapi->client3);
        wasapi->client3 = NULL;
    }
    if (wasapi->client) {
        IAudioClient_Release(wasapi->client);
        wasapi->client = NULL;
    }
    if (wasapi->device) {
        IMMDevice_Release(wasapi->device);
        wasapi->device = NULL;
    }
}

static void wasapi_worker_release(WasapiWorker *wasapi)
{
    wasapi_worker_release_client(wasapi);
    if (wasapi->enumerator) {
        if (wasapi->notification_registered) {
            IMMDeviceEnumerator_UnregisterEndpointNotificationCallback(
                wasapi->enumerator, &wasapi->notification_client);
            wasapi->notification_registered = 0;
        }
        IMMDeviceEnumerator_Release(wasapi->enumerator);
        wasapi->enumerator = NULL;
    }
}

static WasapiWorker *wasapi_worker_ref(WasapiWorker *wasapi)
{
    InterlockedIncrement(&wasapi->references);
    return wasapi;
}

static void wasapi_worker_unref(WasapiWorker *wasapi)
{
    if (!wasapi ||
        InterlockedDecrement(&wasapi->references) != 0) {
        return;
    }
    wasapi_worker_release(wasapi);
    if (wasapi->ready_event) {
        CloseHandle(wasapi->ready_event);
    }
    if (wasapi->start_event) {
        CloseHandle(wasapi->start_event);
    }
    if (wasapi->sample_ready_event) {
        CloseHandle(wasapi->sample_ready_event);
    }
    if (wasapi->device_change_event) {
        CloseHandle(wasapi->device_change_event);
    }
    if (wasapi->stop_event) {
        CloseHandle(wasapi->stop_event);
    }
    if (wasapi->lock_initialized) {
        DeleteCriticalSection(&wasapi->lock);
    }
    free(wasapi->tail_buffer);
    free(wasapi->staging_buffer);
    free(wasapi);
}

static void wasapi_fade_in_s16(
    BYTE *data, UINT32 frames, UINT32 channels,
    UINT32 fade_frames)
{
    int16_t *samples = (int16_t *)data;
    int32_t denominator;
    UINT32 frame;
    UINT32 channel;

    fade_frames = MIN(frames, fade_frames);
    if (!fade_frames) {
        return;
    }
    denominator = (int32_t)fade_frames;
    for (frame = 0; frame < fade_frames; ++frame) {
        int32_t gain = (int32_t)frame + 1;

        for (channel = 0; channel < channels; ++channel) {
            size_t index = (size_t)frame * channels + channel;
            samples[index] = (int16_t)
                ((int32_t)samples[index] * gain / denominator);
        }
    }
}

static void wasapi_fade_out_s16(
    BYTE *data, UINT32 frames, UINT32 channels,
    UINT32 fade_frames)
{
    int16_t *samples = (int16_t *)data;
    UINT32 start_frame;
    int32_t denominator;
    UINT32 frame;
    UINT32 channel;

    fade_frames = MIN(frames, fade_frames);
    if (!fade_frames) {
        return;
    }
    start_frame = frames - fade_frames;
    denominator = (int32_t)fade_frames;
    for (frame = 0; frame < fade_frames; ++frame) {
        int32_t gain = denominator - (int32_t)frame - 1;

        for (channel = 0; channel < channels; ++channel) {
            size_t index =
                (size_t)(start_frame + frame) * channels + channel;
            samples[index] = (int16_t)
                ((int32_t)samples[index] * gain / denominator);
        }
    }
}

static void wasapi_ramp_s16_to_silence(
    BYTE *data, UINT32 start_frame, UINT32 total_frames,
    UINT32 channels, UINT32 ramp_frames, const int16_t *from)
{
    int16_t *samples = (int16_t *)data;
    int32_t denominator;
    UINT32 frame;
    UINT32 channel;

    if (start_frame >= total_frames) {
        return;
    }
    ramp_frames = MIN(ramp_frames, total_frames - start_frame);
    if (!ramp_frames) {
        return;
    }
    denominator = (int32_t)ramp_frames;
    for (frame = 0; frame < ramp_frames; ++frame) {
        int32_t gain = denominator - (int32_t)frame - 1;

        for (channel = 0; channel < channels; ++channel) {
            size_t index =
                (size_t)(start_frame + frame) * channels + channel;
            samples[index] = (int16_t)
                ((int32_t)from[channel] * gain / denominator);
        }
    }
}

static UINT32 wasapi_copy_common_to_staging_locked(
    WasapiWorker *wasapi, UINT32 common_rpos, UINT32 common_live)
{
    HWVoiceOut *hw = wasapi->hw;
    UINT32 free_frames;
    UINT32 copied = 0;
    UINT32 source_pos;
    UINT32 destination_pos;
    UINT32 frames;

    if (!wasapi->staging_buffer || !common_live) {
        return 0;
    }
    free_frames = wasapi->staging_capacity_frames -
        wasapi->staging_live_frames;
    frames = MIN(common_live, free_frames);
    source_pos = common_rpos;
    destination_pos =
        (wasapi->staging_read_frame +
         wasapi->staging_live_frames) %
        wasapi->staging_capacity_frames;
    while (copied < frames) {
        UINT32 chunk = MIN(
            frames - copied,
            MIN((UINT32)hw->samples - source_pos,
                wasapi->staging_capacity_frames -
                    destination_pos));

        memcpy(
            wasapi->staging_buffer +
                destination_pos,
            hw->mix_buf + source_pos,
            (size_t)chunk *
                sizeof(*wasapi->staging_buffer));
        source_pos = (source_pos + chunk) % hw->samples;
        destination_pos =
            (destination_pos + chunk) %
            wasapi->staging_capacity_frames;
        copied += chunk;
    }
    wasapi->staging_live_frames += copied;
    return copied;
}

static UINT32 wasapi_detach_staging_locked(
    WasapiWorker *wasapi, UINT32 max_frames)
{
    HWVoiceOut *hw = wasapi->hw;
    UINT32 available;
    UINT32 copied = 0;
    UINT32 source_pos;
    UINT32 destination_pos;
    UINT32 frames;

    if (!wasapi->tail_buffer ||
        !wasapi->staging_buffer ||
        !wasapi->staging_live_frames) {
        return 0;
    }
    available = wasapi->tail_capacity_frames -
        wasapi->tail_live_frames;
    frames = MIN(
        MIN(wasapi->staging_live_frames, available),
        max_frames);
    source_pos = wasapi->staging_read_frame;
    destination_pos =
        (wasapi->tail_read_frame +
         wasapi->tail_live_frames) %
        wasapi->tail_capacity_frames;
    while (copied < frames) {
        UINT32 chunk = MIN(
            frames - copied,
            MIN(wasapi->staging_capacity_frames - source_pos,
                wasapi->tail_capacity_frames -
                    destination_pos));

        hw->clip(
            wasapi->tail_buffer +
                (size_t)destination_pos * wasapi->channels,
            wasapi->staging_buffer + source_pos,
            chunk);
        source_pos =
            (source_pos + chunk) %
            wasapi->staging_capacity_frames;
        destination_pos =
            (destination_pos + chunk) %
            wasapi->tail_capacity_frames;
        copied += chunk;
    }
    wasapi->tail_live_frames += copied;
    wasapi->staging_read_frame =
        (wasapi->staging_read_frame + copied) %
        wasapi->staging_capacity_frames;
    wasapi->staging_live_frames -= copied;
    return copied;
}

static void wasapi_update_boundary_locked(
    WasapiWorker *wasapi, BYTE *data, UINT32 submitted_frames)
{
    int16_t *samples = (int16_t *)data;
    UINT32 channel;

    for (channel = 0;
         channel < wasapi->channels; ++channel) {
        wasapi->last_sample[channel] =
            samples[((size_t)submitted_frames - 1) *
                    wasapi->channels + channel];
    }
    wasapi->have_last_sample = 1;
}

static void wasapi_reset_boundary_locked(WasapiWorker *wasapi)
{
    wasapi->have_last_sample = 0;
    memset(wasapi->last_sample, 0, sizeof(wasapi->last_sample));
}

static HRESULT wasapi_render_period(WasapiWorker *wasapi)
{
    HWVoiceOut *hw = wasapi->hw;
    BYTE *dst = NULL;
    BYTE *render_data = NULL;
    UINT32 padding = 0;
    UINT32 available;
    UINT32 submitted;
    UINT32 tail_frames = 0;
    UINT32 tail_live = 0;
    UINT32 staging_real = 0;
    int fade_in = 0;
    DWORD flags = AUDCLNT_BUFFERFLAGS_SILENT;
    HRESULT hr;

    hr = IAudioClient_GetCurrentPadding(wasapi->client, &padding);
    if (FAILED(hr)) {
        return hr;
    }
    EnterCriticalSection(&wasapi->lock);
    if (wasapi->backend_drain_pending &&
        !wasapi->staging_live_frames &&
        !wasapi->tail_live_frames &&
        !padding) {
        wasapi->backend_drain_pending = 0;
        wasapi->backend_drain_complete = 1;
    }
    if (padding >= wasapi->buffer_frames) {
        LeaveCriticalSection(&wasapi->lock);
        return S_OK;
    }
    available = wasapi->buffer_frames - padding;

    tail_live = wasapi->tail_live_frames;
    if (wasapi->backend_drain_pending &&
        !tail_live &&
        !wasapi->staging_live_frames) {
        LeaveCriticalSection(&wasapi->lock);
        return S_OK;
    }
    if (!tail_live &&
        !wasapi->active &&
        !wasapi->output_drain_pending) {
        submitted = MIN(available, wasapi->period_frames);
        hr = IAudioRenderClient_GetBuffer(
            wasapi->render, submitted, &dst);
        if (FAILED(hr)) {
            LeaveCriticalSection(&wasapi->lock);
            return hr;
        }
        render_data = dst;
        memset(
            render_data, 0,
            (size_t)submitted * wasapi->block_align);
        wasapi_update_boundary_locked(
            wasapi, render_data, submitted);
        hr = IAudioRenderClient_ReleaseBuffer(
            wasapi->render, submitted,
            AUDCLNT_BUFFERFLAGS_SILENT);
        LeaveCriticalSection(&wasapi->lock);
        return hr;
    }
    if (tail_live) {
        submitted = MIN(available, wasapi->period_frames);
        tail_frames = MIN(tail_live, submitted);
    } else {
        if (wasapi->output_start_pending &&
            (wasapi->staging_live_frames >=
                wasapi->start_threshold_frames ||
             (wasapi->resume_pending &&
              wasapi->staging_live_frames) ||
             wasapi->output_drain_pending)) {
            wasapi->output_start_pending = 0;
            wasapi->resume_pending = 0;
            fade_in = wasapi->fade_in_pending;
        }
        if (wasapi->output_start_pending) {
            submitted = MIN(available, wasapi->period_frames);
            hr = IAudioRenderClient_GetBuffer(
                wasapi->render, submitted, &dst);
            if (FAILED(hr)) {
                LeaveCriticalSection(&wasapi->lock);
                return hr;
            }
            render_data = dst;
            memset(
                render_data, 0,
                (size_t)submitted * wasapi->block_align);
            if (wasapi->have_last_sample &&
                (wasapi->last_sample[0] ||
                 wasapi->last_sample[1])) {
                wasapi_ramp_s16_to_silence(
                    render_data, 0, submitted, wasapi->channels,
                    MAX(wasapi->period_frames / 2, 1),
                    wasapi->last_sample);
                flags = 0;
            }
            wasapi_update_boundary_locked(
                wasapi, render_data, submitted);
            hr = IAudioRenderClient_ReleaseBuffer(
                wasapi->render, submitted, flags);
            LeaveCriticalSection(&wasapi->lock);
            return hr;
        }
        submitted = MIN(
            available, wasapi->staging_live_frames);
        if (!submitted) {
            LeaveCriticalSection(&wasapi->lock);
            return S_OK;
        }
        staging_real = submitted;
    }

    hr = IAudioRenderClient_GetBuffer(
        wasapi->render, submitted, &dst);
    if (FAILED(hr)) {
        LeaveCriticalSection(&wasapi->lock);
        return hr;
    }
    render_data = dst;
    memset(
        render_data, 0,
        (size_t)submitted * wasapi->block_align);
    flags = 0;
    if (tail_frames) {
        UINT32 copied = 0;

        while (copied < tail_frames) {
            UINT32 tail_pos =
                (wasapi->tail_read_frame + copied) %
                wasapi->tail_capacity_frames;
            UINT32 chunk = MIN(
                tail_frames - copied,
                wasapi->tail_capacity_frames - tail_pos);

            memcpy(
                render_data +
                    (size_t)copied * wasapi->block_align,
                wasapi->tail_buffer +
                    (size_t)tail_pos * wasapi->channels,
                (size_t)chunk * wasapi->block_align);
            copied += chunk;
        }
        if (tail_frames == tail_live) {
            if (tail_frames < submitted) {
                int16_t *samples = (int16_t *)render_data;
                int16_t ramp_from[2] = { 0, 0 };
                UINT32 channel;

                for (channel = 0;
                     channel < wasapi->channels; ++channel) {
                    ramp_from[channel] =
                        samples[((size_t)tail_frames - 1) *
                                wasapi->channels + channel];
                }
                wasapi_ramp_s16_to_silence(
                    render_data, tail_frames, submitted,
                    wasapi->channels,
                    MAX(wasapi->period_frames / 2, 1),
                    ramp_from);
            } else {
                wasapi_fade_out_s16(
                    render_data, tail_frames, wasapi->channels,
                    MAX(wasapi->period_frames / 2, 1));
            }
        }
        wasapi_update_boundary_locked(
            wasapi, render_data, submitted);
    } else {
        UINT32 first = MIN(
            staging_real,
            wasapi->staging_capacity_frames -
                wasapi->staging_read_frame);

        if (first) {
            hw->clip(
                render_data,
                wasapi->staging_buffer +
                    wasapi->staging_read_frame,
                first);
        }
        if (staging_real > first) {
            hw->clip(
                render_data +
                    (size_t)first * wasapi->block_align,
                wasapi->staging_buffer,
                staging_real - first);
        }
        if (fade_in) {
            wasapi_fade_in_s16(
                render_data, submitted,
                wasapi->channels,
                MAX(wasapi->period_frames / 2, 1));
        }
        wasapi_update_boundary_locked(
            wasapi, render_data, submitted);
    }

    hr = IAudioRenderClient_ReleaseBuffer(
        wasapi->render, submitted, flags);
    if (FAILED(hr)) {
        LeaveCriticalSection(&wasapi->lock);
        return hr;
    }
    if (tail_frames) {
        wasapi->tail_read_frame =
            (wasapi->tail_read_frame + tail_frames) %
            wasapi->tail_capacity_frames;
        wasapi->tail_live_frames -= tail_frames;
    } else {
        if (fade_in) {
            wasapi->fade_in_pending = 0;
        }
        wasapi->staging_read_frame =
            (wasapi->staging_read_frame + staging_real) %
            wasapi->staging_capacity_frames;
        wasapi->staging_live_frames -= staging_real;
        if (!wasapi->staging_live_frames) {
            wasapi->staging_read_frame = 0;
        }
        wasapi->staging_copy_credit_frames = MIN(
            wasapi->staging_copy_credit_frames + staging_real,
            wasapi->staging_credit_limit_frames);
        if (!wasapi->staging_live_frames &&
            !wasapi->live) {
            wasapi->output_drain_pending = 0;
        }
    }
    LeaveCriticalSection(&wasapi->lock);
    return S_OK;
}

static HRESULT wasapi_client_initialize(
    WasapiWorker *wasapi, bool recovering)
{
    WAVEFORMATEX format;
    WAVEFORMATEX *mix_format = NULL;
    WAVEFORMATEX *closest = NULL;
    REFERENCE_TIME buffer_duration;
    REFERENCE_TIME default_period;
    REFERENCE_TIME minimum_period;
    UINT32 buffer_frames;
    UINT32 period_frames = 0;
    UINT32 default_frames = 0;
    UINT32 fundamental_frames = 0;
    UINT32 minimum_frames = 0;
    UINT32 maximum_frames = 0;
    int client3_initialized = 0;
    HRESULT hr;

    memset(&format, 0, sizeof(format));
    if (!wasapi->enumerator) {
        hr = CoCreateInstance(
            &wasapi_clsid_device_enumerator, NULL, CLSCTX_ALL,
            &wasapi_iid_device_enumerator,
            (void **)&wasapi->enumerator);
        if (FAILED(hr)) {
            goto done;
        }
        hr =
            IMMDeviceEnumerator_RegisterEndpointNotificationCallback(
                wasapi->enumerator,
                &wasapi->notification_client);
        if (FAILED(hr)) {
            goto done;
        }
        wasapi->notification_registered = 1;
    }
    ResetEvent(wasapi->device_change_event);
    hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(
        wasapi->enumerator, eRender, eConsole, &wasapi->device);
    if (FAILED(hr)) {
        goto done;
    }
    hr = IMMDevice_Activate(
        wasapi->device, &wasapi_iid_audio_client, CLSCTX_ALL,
        NULL, (void **)&wasapi->client);
    if (FAILED(hr)) {
        goto done;
    }
    hr = IAudioClient_GetMixFormat(wasapi->client, &mix_format);
    if (FAILED(hr)) {
        goto done;
    }

    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = recovering ?
        wasapi->channels : MIN(wasapi->requested_channels, 2);
    format.nSamplesPerSec = recovering ?
        wasapi->sample_rate : mix_format->nSamplesPerSec;
    format.wBitsPerSample = 16;
    format.nBlockAlign =
        format.nChannels * format.wBitsPerSample / 8;
    format.nAvgBytesPerSec =
        format.nSamplesPerSec * format.nBlockAlign;

    hr = IAudioClient_GetDevicePeriod(
        wasapi->client, &default_period, &minimum_period);
    if (FAILED(hr)) {
        goto done;
    }
    buffer_duration = default_period * WASAPI_BUFFER_PERIODS;
    hr = IAudioClient_IsFormatSupported(
        wasapi->client, AUDCLNT_SHAREMODE_SHARED,
        &format, &closest);
    if (hr != S_OK) {
        hr = AUDCLNT_E_UNSUPPORTED_FORMAT;
        goto done;
    }
    hr = IAudioClient_QueryInterface(
        wasapi->client, &wasapi_iid_audio_client3,
        (void **)&wasapi->client3);
    if (SUCCEEDED(hr)) {
        hr = IAudioClient3_GetSharedModeEnginePeriod(
            wasapi->client3, &format,
            &default_frames, &fundamental_frames,
            &minimum_frames, &maximum_frames);
        if (SUCCEEDED(hr)) {
            UINT32 desired = default_frames;

            hr = IAudioClient3_InitializeSharedAudioStream(
                wasapi->client3,
                AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
                AUDCLNT_STREAMFLAGS_NOPERSIST,
                desired, &format, NULL);
            if (SUCCEEDED(hr)) {
                period_frames = desired;
                client3_initialized = 1;
            }
        }
    }
    if (!client3_initialized) {
        hr = IAudioClient_Initialize(
            wasapi->client, AUDCLNT_SHAREMODE_SHARED,
            AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
            AUDCLNT_STREAMFLAGS_NOPERSIST,
            buffer_duration, 0, &format, NULL);
    }
    if (FAILED(hr)) {
        goto done;
    }
    hr = IAudioClient_SetEventHandle(
        wasapi->client, wasapi->sample_ready_event);
    if (FAILED(hr)) {
        goto done;
    }
    hr = IAudioClient_GetBufferSize(
        wasapi->client, &buffer_frames);
    if (FAILED(hr)) {
        goto done;
    }
    hr = IAudioClient_GetService(
        wasapi->client, &wasapi_iid_render_client,
        (void **)&wasapi->render);
    if (FAILED(hr)) {
        goto done;
    }
    if (!period_frames) {
        period_frames = (UINT32)
            (((uint64_t)default_period * format.nSamplesPerSec +
              9999999) / 10000000);
    }
    period_frames = MAX(period_frames, 1);

    if (!recovering) {
        wasapi->sample_rate = format.nSamplesPerSec;
        wasapi->channels = format.nChannels;
        wasapi->block_align = format.nBlockAlign;
        wasapi->buffer_frames = buffer_frames;
        wasapi->period_frames = period_frames;
        wasapi->start_threshold_frames = MIN(
            (uint64_t)buffer_frames + period_frames,
            UINT32_MAX);
    } else {
        UINT32 credit_limit;

        EnterCriticalSection(&wasapi->lock);
        wasapi->buffer_frames = buffer_frames;
        wasapi->period_frames = period_frames;
        wasapi->start_threshold_frames = MIN(
            (uint64_t)buffer_frames + period_frames,
            wasapi->staging_capacity_frames);
        credit_limit = MIN(
            (uint64_t)buffer_frames + period_frames,
            wasapi->staging_capacity_frames);
        wasapi->staging_credit_limit_frames = credit_limit;
        wasapi->staging_copy_credit_frames =
            wasapi->staging_live_frames >= credit_limit ?
                0 : credit_limit - wasapi->staging_live_frames;
        if (wasapi->active || wasapi->output_drain_pending) {
            wasapi->output_start_pending = 1;
            wasapi->fade_in_pending = 1;
        }
        LeaveCriticalSection(&wasapi->lock);
    }

done:
    if (closest) {
        CoTaskMemFree(closest);
    }
    if (mix_format) {
        CoTaskMemFree(mix_format);
    }
    return hr;
}

static HRESULT wasapi_client_start(WasapiWorker *wasapi)
{
    BYTE *dst;
    HRESULT hr;

    hr = IAudioRenderClient_GetBuffer(
        wasapi->render, wasapi->buffer_frames, &dst);
    if (FAILED(hr)) {
        return hr;
    }
    memset(
        dst, 0,
        (size_t)wasapi->buffer_frames * wasapi->block_align);
    hr = IAudioRenderClient_ReleaseBuffer(
        wasapi->render, wasapi->buffer_frames,
        AUDCLNT_BUFFERFLAGS_SILENT);
    if (FAILED(hr)) {
        return hr;
    }
    return IAudioClient_Start(wasapi->client);
}

static void wasapi_mark_backend_unavailable(WasapiWorker *wasapi)
{
    EnterCriticalSection(&wasapi->lock);
    wasapi->backend_unavailable = 1;
    wasapi->live = 0;
    wasapi->staging_read_frame = 0;
    wasapi->staging_live_frames = 0;
    wasapi->tail_read_frame = 0;
    wasapi->tail_live_frames = 0;
    wasapi_reset_boundary_locked(wasapi);
    wasapi->staging_copy_credit_frames =
        wasapi->staging_credit_limit_frames;
    wasapi->output_start_pending = wasapi->active;
    wasapi->output_drain_pending = 0;
    if (wasapi->backend_drain_pending) {
        wasapi->backend_drain_pending = 0;
        wasapi->backend_drain_complete = 1;
    }
    LeaveCriticalSection(&wasapi->lock);
}

static DWORD wasapi_recovery_wait_ms(const WasapiWorker *wasapi)
{
    uint64_t wait_ms =
        ((uint64_t)wasapi->buffer_frames * 1000 +
         wasapi->sample_rate - 1) / wasapi->sample_rate;

    return (DWORD)MAX(MIN(wait_ms, (uint64_t)MAXDWORD), 1);
}

static DWORD wasapi_wait_for_recovery(WasapiWorker *wasapi)
{
    HANDLE events[2] = {
        wasapi->stop_event,
        wasapi->device_change_event,
    };
    DWORD result = WaitForMultipleObjects(
        2, events, FALSE, wasapi_recovery_wait_ms(wasapi));

    if (result == WAIT_OBJECT_0 + 1) {
        ResetEvent(wasapi->device_change_event);
    }
    return result;
}

static DWORD WINAPI wasapi_render_thread(void *opaque)
{
    WasapiWorker *wasapi = opaque;
    HANDLE startup_events[2];
    HANDLE render_events[3];
    DWORD wait_result;
    HRESULT hr = S_OK;
    int ready_signaled = 0;
    int com_initialized = 0;
    int started = 0;
    int recovery_logged = 0;
    HMODULE avrt_module = NULL;
    HANDLE mmcss_handle = NULL;
    WasapiAvRevertMmThreadCharacteristics mmcss_revert = NULL;
    DWORD mmcss_task_index = 0;

    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (FAILED(hr)) {
        goto done;
    }
    com_initialized = 1;

    avrt_module = LoadLibraryW(L"avrt.dll");
    if (avrt_module) {
        WasapiAvSetMmThreadCharacteristicsW mmcss_set =
            (WasapiAvSetMmThreadCharacteristicsW)GetProcAddress(
                avrt_module, "AvSetMmThreadCharacteristicsW");
        mmcss_revert =
            (WasapiAvRevertMmThreadCharacteristics)GetProcAddress(
                avrt_module, "AvRevertMmThreadCharacteristics");
        if (mmcss_set && mmcss_revert) {
            mmcss_handle = mmcss_set(
                L"Pro Audio", &mmcss_task_index);
        }
    }

    startup_events[0] = wasapi->stop_event;
    startup_events[1] = wasapi->start_event;
    render_events[0] = wasapi->stop_event;
    render_events[1] = wasapi->sample_ready_event;
    render_events[2] = wasapi->device_change_event;

    while (WaitForSingleObject(
               wasapi->stop_event, 0) != WAIT_OBJECT_0) {
        hr = wasapi_client_initialize(wasapi, started);
        if (FAILED(hr)) {
            if (!ready_signaled) {
                goto done;
            }
            wasapi_worker_release_client(wasapi);
            wasapi_mark_backend_unavailable(wasapi);
            if (!recovery_logged) {
                wasapi_log_hresult("device recovery", hr);
                recovery_logged = 1;
            }
            wait_result = wasapi_wait_for_recovery(wasapi);
            if (wait_result == WAIT_OBJECT_0) {
                hr = S_OK;
                break;
            }
            if (wait_result == WAIT_FAILED) {
                hr = HRESULT_FROM_WIN32(GetLastError());
                break;
            }
            continue;
        }

        if (!ready_signaled) {
            wasapi->ready_hr = S_OK;
            SetEvent(wasapi->ready_event);
            ready_signaled = 1;
            wait_result = WaitForMultipleObjects(
                2, startup_events, FALSE, INFINITE);
            if (wait_result != WAIT_OBJECT_0 + 1) {
                hr = S_OK;
                break;
            }
            started = 1;
        }

        hr = wasapi_client_start(wasapi);
        if (FAILED(hr)) {
            wasapi_worker_release_client(wasapi);
            wasapi_mark_backend_unavailable(wasapi);
            if (!recovery_logged) {
                wasapi_log_hresult("device recovery", hr);
                recovery_logged = 1;
            }
            wait_result = wasapi_wait_for_recovery(wasapi);
            if (wait_result == WAIT_OBJECT_0) {
                hr = S_OK;
                break;
            }
            if (wait_result == WAIT_FAILED) {
                hr = HRESULT_FROM_WIN32(GetLastError());
                break;
            }
            continue;
        }
        if (recovery_logged) {
            AUD_log(AUDIO_CAP, "device recovery completed\n");
            recovery_logged = 0;
        }
        EnterCriticalSection(&wasapi->lock);
        wasapi->backend_unavailable = 0;
        LeaveCriticalSection(&wasapi->lock);

        SetThreadPriority(
            GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
        while (true) {
            wait_result = WaitForMultipleObjects(
                3, render_events, FALSE, INFINITE);
            if (wait_result == WAIT_OBJECT_0) {
                hr = S_OK;
                break;
            }
            if (wait_result == WAIT_OBJECT_0 + 2) {
                ResetEvent(wasapi->device_change_event);
                hr = AUDCLNT_E_DEVICE_INVALIDATED;
                break;
            }
            if (wait_result != WAIT_OBJECT_0 + 1) {
                hr = HRESULT_FROM_WIN32(GetLastError());
                break;
            }
            hr = wasapi_render_period(wasapi);
            if (FAILED(hr)) {
                break;
            }
        }
        wasapi_worker_release_client(wasapi);
        if (wait_result == WAIT_OBJECT_0) {
            break;
        }
        wasapi_mark_backend_unavailable(wasapi);
        if (!recovery_logged) {
            wasapi_log_hresult("device recovery", hr);
            recovery_logged = 1;
        }
    }

done:
    if (!ready_signaled) {
        wasapi->ready_hr = hr;
        SetEvent(wasapi->ready_event);
    }
    wasapi_worker_release(wasapi);
    if (com_initialized) {
        CoUninitialize();
    }
    if (mmcss_handle) {
        mmcss_revert(mmcss_handle);
    }
    if (avrt_module) {
        FreeLibrary(avrt_module);
    }
    wait_result = FAILED(hr) ? 1 : 0;
    wasapi_worker_unref(wasapi);
    return wait_result;
}

static void wasapi_stop_worker(
    WasapiVoiceOut *voice, bool wait_for_exit)
{
    WasapiWorker *wasapi = voice->worker;
    DWORD wait_result;

    if (!wasapi) {
        return;
    }
    if (wasapi->stop_event) {
        SetEvent(wasapi->stop_event);
    }
    if (wasapi->start_event) {
        SetEvent(wasapi->start_event);
    }
    if (voice->thread) {
        if (wait_for_exit) {
            wait_result = WaitForSingleObject(
                voice->thread, INFINITE);
            if (wait_result != WAIT_OBJECT_0) {
                AUD_log(
                    AUDIO_CAP,
                    "worker wait failed status=%lu error=%lu\n",
                    (unsigned long)wait_result,
                    (unsigned long)GetLastError());
                abort();
            }
        }
        CloseHandle(voice->thread);
        voice->thread = NULL;
    }
    voice->worker = NULL;
    wasapi_worker_unref(wasapi);
}

static void wasapi_release_out(WasapiVoiceOut *voice)
{
    wasapi_stop_worker(voice, true);
}

static void wasapi_abandon_out(WasapiVoiceOut *voice)
{
    wasapi_stop_worker(voice, false);
}

static int wasapi_init_out(HWVoiceOut *hw, struct audsettings *as,
                           void *drv_opaque)
{
    WasapiVoiceOut *voice = (WasapiVoiceOut *)hw;
    WasapiWorker *wasapi = calloc(1, sizeof(*wasapi));
    struct audsettings obtained = *as;
    uint64_t scheduler_frames;
    DWORD wait_result;

    (void)drv_opaque;
    if (!wasapi) {
        return -1;
    }
    wasapi->references = 1;
    wasapi->notification_references = 1;
    wasapi->notification_client.lpVtbl =
        &wasapi_notification_vtbl;
    voice->worker = wasapi;
    wasapi->requested_channels = as->nchannels;
    wasapi->ready_hr = E_PENDING;
    InitializeCriticalSection(&wasapi->lock);
    wasapi->lock_initialized = 1;
    wasapi->ready_event = CreateEvent(NULL, TRUE, FALSE, NULL);
    wasapi->start_event =
        CreateEvent(NULL, TRUE, FALSE, NULL);
    wasapi->sample_ready_event =
        CreateEvent(NULL, FALSE, FALSE, NULL);
    wasapi->device_change_event =
        CreateEvent(NULL, TRUE, FALSE, NULL);
    wasapi->stop_event = CreateEvent(NULL, TRUE, FALSE, NULL);
    if (!wasapi->ready_event || !wasapi->start_event ||
        !wasapi->sample_ready_event ||
        !wasapi->device_change_event || !wasapi->stop_event) {
        wasapi_release_out(voice);
        return -1;
    }

    wasapi_worker_ref(wasapi);
    voice->thread = CreateThread(
        NULL, 0, wasapi_render_thread, wasapi, 0, NULL);
    if (!voice->thread) {
        wasapi_worker_unref(wasapi);
        wasapi_release_out(voice);
        return -1;
    }
    wait_result = WaitForSingleObject(wasapi->ready_event, 10000);
    if (wait_result == WAIT_TIMEOUT) {
        AUD_log(AUDIO_CAP, "render thread initialization timed out\n");
        wasapi_abandon_out(voice);
        return -1;
    }
    if (wait_result != WAIT_OBJECT_0) {
        AUD_log(
            AUDIO_CAP,
            "render thread initialization wait failed"
            " status=%lu error=%lu\n",
            (unsigned long)wait_result,
            (unsigned long)GetLastError());
        wasapi_abandon_out(voice);
        return -1;
    }
    if (FAILED(wasapi->ready_hr)) {
        wasapi_log_hresult(
            "render thread initialization", wasapi->ready_hr);
        wasapi_release_out(voice);
        return -1;
    }

    obtained.freq = wasapi->sample_rate;
    obtained.nchannels = wasapi->channels;
    obtained.fmt = AUD_FMT_S16;
    obtained.endianness = 0;
    audio_pcm_init_info(&hw->info, &obtained);
    scheduler_frames = MAX(
        (uint64_t)wasapi->buffer_frames,
        (uint64_t)wasapi->period_frames * WASAPI_BUFFER_PERIODS);
    hw->samples = (int)MIN(
        scheduler_frames * 2,
        INT_MAX / 2);
    wasapi->start_threshold_frames =
        MIN(wasapi->start_threshold_frames, (UINT32)hw->samples);
    wasapi->tail_capacity_frames = (UINT32)hw->samples * 2;
    wasapi->tail_buffer = calloc(
        (size_t)wasapi->tail_capacity_frames *
            wasapi->channels,
        sizeof(*wasapi->tail_buffer));
    wasapi->staging_buffer = calloc(
        hw->samples,
        sizeof(*wasapi->staging_buffer));
    wasapi->staging_capacity_frames = hw->samples;
    wasapi->staging_credit_limit_frames = MIN(
        (uint64_t)wasapi->buffer_frames +
            wasapi->period_frames,
        wasapi->staging_capacity_frames);
    wasapi->staging_copy_credit_frames =
        wasapi->staging_credit_limit_frames;
    if (!wasapi->tail_buffer ||
        !wasapi->staging_buffer) {
        free(wasapi->tail_buffer);
        wasapi->tail_buffer = NULL;
        free(wasapi->staging_buffer);
        wasapi->staging_buffer = NULL;
        wasapi_release_out(voice);
        return -1;
    }
    wasapi->hw = hw;
    AUD_log(AUDIO_CAP,
            "event-output mode=shared rate=%u channels=%u buffer_frames=%u"
            " period_frames=%u common_frames=%d threshold=%u"
            " credit_limit=%u\n",
            wasapi->sample_rate, wasapi->channels,
            wasapi->buffer_frames, wasapi->period_frames,
            hw->samples,
            wasapi->start_threshold_frames,
            wasapi->staging_credit_limit_frames);
    SetEvent(wasapi->start_event);
    return 0;
}

static void wasapi_fini_out(HWVoiceOut *hw)
{
    WasapiVoiceOut *voice = (WasapiVoiceOut *)hw;

    wasapi_release_out(voice);
}

static int wasapi_run_out(HWVoiceOut *hw, int live)
{
    WasapiVoiceOut *voice = (WasapiVoiceOut *)hw;
    WasapiWorker *wasapi = voice->worker;
    int drain_pending;
    UINT32 copy_budget;
    UINT32 copied;
    UINT32 common_rpos;

    EnterCriticalSection(&wasapi->lock);
    common_rpos = hw->rpos;
    if (wasapi->backend_unavailable) {
        copied = (UINT32)MAX(live, 0);
        hw->rpos = (common_rpos + copied) % hw->samples;
        wasapi->live = 0;
        wasapi->output_drain_pending = 0;
        LeaveCriticalSection(&wasapi->lock);
        return (int)copied;
    }
    copy_budget = MIN(
        (UINT32)MAX(live, 0),
        wasapi->staging_copy_credit_frames);
    copied = wasapi_copy_common_to_staging_locked(
        wasapi, common_rpos, copy_budget);
    hw->rpos = (common_rpos + copied) % hw->samples;
    wasapi->staging_copy_credit_frames -= copied;
    wasapi->live = live - (int)copied;
    drain_pending =
        hw->pending_disable &&
        (wasapi->live > 0 ||
         wasapi->staging_live_frames > 0);
    wasapi->output_drain_pending = drain_pending;
    LeaveCriticalSection(&wasapi->lock);
    return (int)copied;
}

static int wasapi_write(SWVoiceOut *sw, void *buf, int len)
{
    return audio_pcm_sw_write(sw, buf, len);
}

static int wasapi_is_drained_out(HWVoiceOut *hw)
{
    WasapiVoiceOut *voice = (WasapiVoiceOut *)hw;
    WasapiWorker *wasapi = voice->worker;
    int drained;

    EnterCriticalSection(&wasapi->lock);
    drained = wasapi->backend_drain_complete;
    LeaveCriticalSection(&wasapi->lock);
    return drained;
}

static int wasapi_ctl_out(HWVoiceOut *hw, int cmd, ...)
{
    WasapiVoiceOut *voice = (WasapiVoiceOut *)hw;
    WasapiWorker *wasapi = voice->worker;

    switch (cmd) {
    case VOICE_ENABLE:
        EnterCriticalSection(&wasapi->lock);
        if (wasapi->suspended) {
            wasapi->active = 1;
            wasapi->output_start_pending = 1;
            wasapi->output_drain_pending = 0;
            wasapi->backend_drain_pending = 0;
            wasapi->backend_drain_complete = 0;
            wasapi->resume_pending = 1;
            wasapi->fade_in_pending = 1;
            wasapi->suspended = 0;
            LeaveCriticalSection(&wasapi->lock);
            SetEvent(wasapi->sample_ready_event);
            return 0;
        }
        wasapi->live = 0;
        wasapi->active = 1;
        wasapi->output_start_pending = 1;
        wasapi->output_drain_pending = 0;
        wasapi->backend_drain_pending = 0;
        wasapi->backend_drain_complete = 0;
        wasapi->resume_pending = 0;
        wasapi->fade_in_pending = 1;
        wasapi->staging_read_frame = 0;
        wasapi->staging_live_frames = 0;
        wasapi->staging_copy_credit_frames =
            wasapi->staging_credit_limit_frames;
        LeaveCriticalSection(&wasapi->lock);
        SetEvent(wasapi->sample_ready_event);
        return 0;

    case VOICE_DISABLE: {
        int graceful_drain = hw->pending_disable;

        EnterCriticalSection(&wasapi->lock);
        if (!graceful_drain) {
            wasapi->active = 0;
            wasapi->output_start_pending = 0;
            wasapi->output_drain_pending = 0;
            wasapi->backend_drain_pending = 0;
            wasapi->backend_drain_complete = 1;
            wasapi->suspended = 1;
            wasapi->resume_pending = 0;
            wasapi->fade_in_pending = 0;
            LeaveCriticalSection(&wasapi->lock);
            SetEvent(wasapi->sample_ready_event);
            return 0;
        }
        wasapi_detach_staging_locked(
            wasapi, wasapi->staging_live_frames);
        wasapi->live = 0;
        wasapi->active = 0;
        wasapi->output_start_pending = 0;
        wasapi->output_drain_pending = 0;
        wasapi->backend_drain_pending =
            !wasapi->backend_unavailable;
        wasapi->backend_drain_complete =
            wasapi->backend_unavailable;
        wasapi->suspended = 0;
        wasapi->resume_pending = 0;
        wasapi->fade_in_pending = 0;
        wasapi->staging_read_frame = 0;
        wasapi->staging_live_frames = 0;
        LeaveCriticalSection(&wasapi->lock);
        SetEvent(wasapi->sample_ready_event);
        return 0;
    }
    }
    return 0;
}

static int wasapi_init_in(HWVoiceIn *hw, struct audsettings *as,
                          void *drv_opaque)
{
    WasapiState *state = drv_opaque;
    return dsound_audio_driver.pcm_ops->init_in(
        hw, as, state->dsound_opaque);
}

static void wasapi_fini_in(HWVoiceIn *hw)
{
    dsound_audio_driver.pcm_ops->fini_in(hw);
}

static int wasapi_run_in(HWVoiceIn *hw)
{
    return dsound_audio_driver.pcm_ops->run_in(hw);
}

static int wasapi_read(SWVoiceIn *sw, void *buf, int len)
{
    return dsound_audio_driver.pcm_ops->read(sw, buf, len);
}

static int wasapi_ctl_in(HWVoiceIn *hw, int cmd, ...)
{
    return dsound_audio_driver.pcm_ops->ctl_in(hw, cmd);
}

static void *wasapi_audio_init(void)
{
    WasapiState *state = g_new0(WasapiState, 1);

    state->dsound_opaque = dsound_audio_driver.init();
    if (!state->dsound_opaque) {
        g_free(state);
        return NULL;
    }
    return state;
}

static void wasapi_audio_fini(void *opaque)
{
    WasapiState *state = opaque;

    if (state->dsound_opaque) {
        dsound_audio_driver.fini(state->dsound_opaque);
    }
    g_free(state);
}

static struct audio_option wasapi_options[] = {
    { /* End of list */ }
};

static struct audio_pcm_ops wasapi_pcm_ops = {
    .init_out = wasapi_init_out,
    .fini_out = wasapi_fini_out,
    .run_out = wasapi_run_out,
    .write = wasapi_write,
    .ctl_out = wasapi_ctl_out,
    .is_drained_out = wasapi_is_drained_out,
    .init_in = wasapi_init_in,
    .fini_in = wasapi_fini_in,
    .run_in = wasapi_run_in,
    .read = wasapi_read,
    .ctl_in = wasapi_ctl_in,
};

static struct audio_driver wasapi_audio_driver = {
    .name = "wasapi",
    .descr = "Windows Audio Session API",
    .options = wasapi_options,
    .init = wasapi_audio_init,
    .fini = wasapi_audio_fini,
    .pcm_ops = &wasapi_pcm_ops,
    .can_be_default = 1,
    .max_voices_out = 1,
    .max_voices_in = 1,
    .voice_size_out = sizeof(WasapiVoiceOut),
};

static void register_audio_wasapi(void)
{
    wasapi_audio_driver.voice_size_in =
        dsound_audio_driver.voice_size_in;
    audio_driver_register(&wasapi_audio_driver);
}
type_init(register_audio_wasapi);
