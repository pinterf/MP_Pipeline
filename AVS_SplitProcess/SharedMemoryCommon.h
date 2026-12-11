#pragma once

#include "avisynth.h"
#include "platform.h"
#include "TwoSidedLock.h"
#include "NonCopyableClassBase.h"
#include "SystemChar.h"
#include "SpinLock.h"
#include "CondVar.h"
#include "slave_common.h"
#include "PropsChannel.h"
#include "ActivitySignal.h"

#include <stddef.h>
#include <stdint.h>
#include <atomic>
#include <string>
#include <vector>
#include <memory>

// Four ASCII characters as a 32 bit number, the first character in the highest byte (so the hex
// value reads as the text; in memory, little-endian, the bytes are in reverse order).
constexpr uint32_t make_signature(char c1, char c2, char c3, char c4)
{
    return ((uint32_t)(uint8_t)c1 << 24) | ((uint32_t)(uint8_t)c2 << 16) | ((uint32_t)(uint8_t)c3 << 8) | (uint32_t)(uint8_t)c4;
}

// Identifies the layout of the shared memory below ("MPS": MP_Pipeline shared memory, the last
// character is the layout version). Change it whenever the layout or the meaning of a field
// changes, so that mismatching server and client binaries (e.g. a stale .win32/.win64 slave)
// fail cleanly instead of misreading the mapping. The next one is 'Q'.
//   "MPSN" (0x4d50534e): up to the 2.0 development
//   "MPSO" (0x4d50534f): activity counter (ActivitySignal), 2.0
//   "MPSP" (0x4d505350): audio (REQ_GETAUDIO, audio buffer per clip)
static const uint32_t SHARED_MEMORY_SOURCE_SIGNATURE = make_signature('M', 'P', 'S', 'P');
static_assert(SHARED_MEMORY_SOURCE_SIGNATURE == 0x4d505350, "make_signature");

// size of the audio buffer of a clip with audio; a larger GetAudio request is split into
// requests of this size (about 2.7 s of 48 kHz stereo float audio, 16 KB per frame at 25 fps)
static const uint32_t AUDIO_BUFFER_SIZE = 1024 * 1024;

// Planes of a frame in the order they are stored in the shared frame buffer, returns their count:
// packed formats (RGB24/32/48/64, YUY2) and Y: 1 (PLANAR_Y means the whole packed frame),
// YA: Y, A; YUV(A): Y, U, V(, A); planar RGB(A): G, B, R(, A).
// Uses only VideoInfo functions older than interface V13, also for the V13 formats.
int get_transfer_planes(const VideoInfo& vi, int planes[4]);

// The AviSynth+ interface version a process needs for frames of pixel_type (its core must know the
// format: an older one computes wrong plane sizes and lacks the VideoInfo linkage entries): 15 for
// 16 bit float (half) samples, 13 for the V13 formats (YA, 4:4:0, alpha or more than 8 bits for
// 4:1:1 and 4:1:0), 0 for the others. what: the formats, for a message.
int pixel_type_interface_version(int pixel_type, const char** what = nullptr);

// Throws (env->ThrowError, the message starts with filter_name) when the core of this process does
// not know pixel_type, see pixel_type_interface_version.
void check_pixel_type_supported(int pixel_type, const char* filter_name, IScriptEnvironment* env);

typedef enum _request_type_t
{
    REQ_EMPTY = 0,
    REQ_GETFRAME,
    REQ_GETPARITY,
    REQ_GETAUDIO
} request_type_t;

// a request, local copy
typedef struct _shared_memory_source_request_t
{
    request_type_t request_type;
    int clip_index;
    int frame_number;
    int sequence_number;
    // REQ_GETAUDIO: the samples to read, count is at most audio_buffer_samples of the clip
    int64_t audio_start;
    int64_t audio_count;
} shared_memory_source_request_t;

// The request slot in the shared memory, protected by request_lock.
// sequence_number is also read without the lock (by the client checking whether the server
// took its request), so every field is atomic.
typedef struct _shared_request_slot_t
{
    std::atomic<int32_t> request_type; // request_type_t
    std::atomic<int32_t> clip_index;
    std::atomic<int32_t> frame_number;
    std::atomic<int32_t> sequence_number;
    std::atomic<int64_t> audio_start;
    std::atomic<int64_t> audio_count;
} shared_request_slot_t;

// a parity response, local copy, packed into the 64 bit value of the shared slot
typedef union _parity_response_t
{
    struct
    {
        int32_t frame_number;
        int16_t sequence_number;
        int8_t requested_client_count;
        uint8_t parity; // 0x80: valid, 0x01: the parity
    };
    int64_t value;
} parity_response_t;

typedef struct _frame_response_t
{
    // protects the frame buffer, props, and the changes of the fields below
    spin_lock_t lock;

    // atomic: the server reads them without taking the lock (only its thread changes
    // frame_number), and the client count changes on both sides
    std::atomic<int32_t> frame_number;
    std::atomic<int32_t> requested_client_count;

    std::atomic<bool> is_prefetch;
    std::atomic<int32_t> prefetch_hit;

    // frame properties of the frame in this response slot, protected by the lock
    props_slot_state_t props;

} frame_response_t;

// alignas instead of __declspec(align): GCC ignores the latter here, which would give a
// different layout than the MSVC builds (the other side of the mapping may be either)
typedef struct alignas(64) _shared_memory_clip_info_t
{
    // --- immutable after initialization ---
    VideoInfo vi;

    // buffer size of ONE frame
    uint32_t frame_buffer_size;
    // relative to the beginning of the mapped region
    uint32_t frame_buffer_offset[2];

    int32_t frame_pitch;
    int32_t frame_pitch_uv;
    int32_t frame_pitch_a;

    // relative to the beginning of buffer 
    int32_t frame_offset_u;
    int32_t frame_offset_v;
    int32_t frame_offset_a;

    // relative to the beginning of the mapped region, PROPS_INLINE_SIZE bytes each
    uint32_t props_inline_offset[2];

    // audio buffer, relative to the beginning of the mapped region, and its size in samples;
    // both 0 when the clip has no audio (or "### audio: off")
    uint32_t audio_buffer_offset;
    uint32_t audio_buffer_samples;
    // --------------------------------------

    // the changing part starts on a cache line, so only one cache line is affected when
    // someone changes its content

    // response index: LSB of the frame number is used as index to the arrays
    // parity_response_t values, changed with compare_exchange
    alignas(64) std::atomic<int64_t> parity_response[2];

    frame_response_t frame_response[2];

    // audio: a client holds audio_client_lock from its REQ_GETAUDIO request until it has copied
    // the samples out of the audio buffer (one audio reader per clip at a time); the server
    // fills the buffer, then sets audio_sequence to the sequence number of the request and
    // signals audio_signal of the clip
    alignas(64) spin_lock_t audio_client_lock;
    std::atomic<int32_t> audio_sequence;
} shared_memory_clip_info_t;

// position of a plane (one of get_transfer_planes) in a frame buffer of the clip
inline int plane_buffer_offset(const shared_memory_clip_info_t& info, int plane)
{
    switch (plane)
    {
    case PLANAR_U: case PLANAR_B: return info.frame_offset_u;
    case PLANAR_V: case PLANAR_R: return info.frame_offset_v;
    case PLANAR_A: return info.frame_offset_a;
    default: return 0; // Y, G, packed
    }
}

inline int plane_buffer_pitch(const shared_memory_clip_info_t& info, int plane)
{
    switch (plane)
    {
    case PLANAR_U: case PLANAR_B: case PLANAR_V: case PLANAR_R: return info.frame_pitch_uv;
    case PLANAR_A: return info.frame_pitch_a;
    default: return info.frame_pitch;
    }
}

// the object state, local copy, packed into the 32 bit value of the shared object_state
typedef union _object_state_t
{
    struct
    {
        uint16_t client_count;
        uint8_t shutdown;
        uint8_t sequence_number;
    };
    int32_t state_value;
} object_state_t;

typedef struct _shared_memory_source_header_t
{
    uint32_t signature;
    int32_t clip_count;
    uint32_t server_process_id; // the clients watch it: a killed or crashed server ends their waits

    std::atomic<uint32_t> client_process_ids[MAX_SLAVES + 1];

    // object_state_t value, changed with compare_exchange
    std::atomic<int32_t> object_state;

    // incremented on every activity the server thread has to look at (ActivitySignal)
    std::atomic<uint32_t> activity;

    spin_lock_t request_lock;
    shared_request_slot_t request;

    // written by the server before it signals the shutdown in object_state
    char error_msg[1024];
    shared_memory_clip_info_t clips[1];
} shared_memory_source_header_t;

inline object_state_t load_object_state(const shared_memory_source_header_t* header)
{
    object_state_t state;
    state.state_value = header->object_state.load();
    return state;
}

// The layout must be the same for every compiler, bitness and data model (both sides of the
// mapping): fixed-width types only. The atomics must be lock-free (address-free, so they work
// across processes) and have the size and alignment of the plain types.
static_assert(std::atomic<int32_t>::is_always_lock_free && std::atomic<uint32_t>::is_always_lock_free &&
    std::atomic<int64_t>::is_always_lock_free && std::atomic<bool>::is_always_lock_free,
    "The shared memory atomics must be lock-free.");
static_assert(sizeof(bool) == 1, "bool must be 1 byte.");
static_assert(sizeof(std::atomic<int32_t>) == 4 && sizeof(std::atomic<uint32_t>) == 4 && sizeof(std::atomic<bool>) == 1,
    "Unexpected std::atomic size.");
static_assert(sizeof(std::atomic<int64_t>) == 8 && alignof(std::atomic<int64_t>) == 8, "std::atomic<int64_t> must be 8 bytes, 8 byte aligned.");
static_assert(sizeof(object_state_t) == sizeof(int32_t), "Size of object_state_t must be the same as size of int32_t.");
static_assert(sizeof(parity_response_t) == sizeof(int64_t), "Size of parity_response_t must be the same as size of int64_t.");
static_assert(alignof(shared_memory_clip_info_t) == 64, "shared_memory_clip_info_t must be 64 byte aligned.");
static_assert(offsetof(shared_memory_clip_info_t, parity_response) % 64 == 0, "The changing part of shared_memory_clip_info_t must start on a cache line.");
static_assert(offsetof(shared_memory_clip_info_t, audio_client_lock) % 64 == 0, "The audio part of shared_memory_clip_info_t must start on a cache line.");
static_assert(offsetof(shared_request_slot_t, audio_start) == 16 && sizeof(shared_request_slot_t) == 32, "Unexpected shared_request_slot_t layout.");

class ClipSyncGroup
{
public:
    ClipSyncGroup(const sys_string& name, int clip_index, shared_memory_clip_info_t& clip_info, bool is_server, ActivitySignal* activity);
    std::vector<std::unique_ptr<CondVar> > response_conds;
    // the server tells the waiting audio reader that the audio buffer is filled; only for a
    // clip with audio. The server thread never waits on it (no activity signal).
    std::unique_ptr<TwoSidedLock> audio_signal;
};

// provide compatibility with TCPDeliver
sys_string get_shared_memory_key(const char* key1, int key2);
// the start of every key (and object name) of an MP_Pipeline instance: key1 is its instance id
sys_string get_shared_memory_key_prefix(const char* key1);

int get_response_index(int frame_number);

class SharedMemorySourceManager : private NonCopyableClassBase
{
public:
    
    SharedMemorySourceManager(const sys_string key, int clip_count, const VideoInfo vi_array[]);
    SharedMemorySourceManager(const sys_string key);
    ~SharedMemorySourceManager();
    shared_memory_source_header_t* header;
    // base name of all kernel objects of this instance
    const sys_string key;

    void check_data_buffer_integrity(int clip_index, int response_object_id);

    unsigned char* frame_buffer(int clip_index, int response_index) const
    {
        return (unsigned char*)header + header->clips[clip_index].frame_buffer_offset[response_index];
    }
    unsigned char* props_inline_area(int clip_index, int response_index) const
    {
        return (unsigned char*)header + header->clips[clip_index].props_inline_offset[response_index];
    }
    unsigned char* audio_buffer(int clip_index) const
    {
        return (unsigned char*)header + header->clips[clip_index].audio_buffer_offset;
    }
    void check_audio_buffer_integrity(int clip_index);

    void signal_shutdown();

    // wakes the server thread; also signaled by the request and response locks
    std::unique_ptr<ActivitySignal> activity;
    std::unique_ptr<CondVar> request_cond;
    std::unique_ptr<TwoSidedLock> parity_signal;
    std::vector< std::unique_ptr<ClipSyncGroup> > sync_groups;

private:
    void init_server(const SYSCHAR* mapping_name, int clip_count, const VideoInfo vi_array[]);
    void init_client(const SYSCHAR* mapping_name);
    void init_sync_objects(const sys_string& key, int clip_count);

    bool _is_server;

    platform::SharedMapping _mapping;
    
};

class SharedMemorySourceClientLockAcquire : private NonCopyableClassBase
{
public:
    SharedMemorySourceClientLockAcquire(SharedMemorySourceManager& manager);
    ~SharedMemorySourceClientLockAcquire();
private:
    void do_lock(short increment);
    SharedMemorySourceManager& _manager;
};