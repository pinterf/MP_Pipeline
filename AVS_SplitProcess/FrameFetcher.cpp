#include "common.h"
#include "FrameFetcher.h"

// #define ENABLE_TRACING
#define TRACE_PREFIX "FrameFetcher"
#include "trace.h"
#include "utils.h"

#include <algorithm>
#include <system_error>
#include <assert.h>


using namespace std;




unsigned FrameFetcher::thread_proc()
{

    try
    {
        while (!_shutdown)
        {
            ClipInfo* clip_to_fetch = NULL;
            int requested_frame = -1;
            function<void (void)> callback(nullptr);

            bool has_no_work = false;

            { // lock start
                std::lock_guard<std::mutex> lock(_lock);
                if (_worker_callback) {
                    callback = _worker_callback;
                } else if (_fetch_info.is_fetching) {
                    clip_to_fetch = &_clips[_fetch_info.clip_index];
                    requested_frame = _fetch_info.frame_number;
                    if (!clip_to_fetch->error_msg.empty())
                    {
                        _fetch_info.is_fetching = false;
                        continue;
                    }
                    if (clip_to_fetch->cache_frame_start <= requested_frame && 
                        clip_to_fetch->cache_frame_start + (int)clip_to_fetch->frame_cache.size() > requested_frame)
                    {
                        // let the waiting thread get its frame first
                        clip_to_fetch = NULL;
                        requested_frame = -1;
                    }
                } else {
                    int max_cache_space = 0;
                    int prefetch_clip_index = -1;
                    for (size_t i = 0; i < (int)_clips.size(); i++)
                    {
                        ClipInfo& clip = _clips[i];
                        if (clip.paused)
                        {
                            continue;
                        }
                        const int cache_end = clip.cache_frame_start + (int)clip.frame_cache.size();
                        int next_uncached_frame;
                        int cache_space = _max_cache_frames - (int)clip.frame_cache.size();
                        if (clip.direction < 0)
                        {
                            // backward: below the cached frames; the frames more than cache_behind
                            // above the last request may go
                            if (clip.frame_cache.empty() || clip.cache_frame_start <= 0)
                            {
                                continue;
                            }
                            next_uncached_frame = clip.cache_frame_start - 1;
                            cache_space += max(0, (cache_end - 1 - clip.last_requested_frame) - _cache_behind);
                        } else {
                            next_uncached_frame = cache_end;
                            if (next_uncached_frame >= clip.vi.num_frames)
                            {
                                continue;
                            }
                            cache_space += max(0, (clip.last_requested_frame - clip.cache_frame_start) - _cache_behind);
                        }
                        if (cache_space <= 0)
                        {
                            continue;
                        }
                        if (!clip.error_msg.empty())
                        {
                            continue;
                        }
                        if (cache_space > max_cache_space)
                        {
                            clip_to_fetch = &clip;
                            requested_frame = next_uncached_frame;
                            max_cache_space = cache_space;
                            prefetch_clip_index = (int)i;
                            assert(requested_frame >= 0);
                        }
                    }
                    if (!clip_to_fetch)
                    {
                        TRACE("Cache is full");
                        has_no_work = true;
                    } else {
                        TRACE("Prefetching clip %d, frame %d", prefetch_clip_index, requested_frame);
                    }
                }
            } // lock end

            if (callback)
            {
                callback();
                { // lock start
                    std::lock_guard<std::mutex> lock(_lock);
                    _worker_callback = nullptr;
                } // lock end
                work_item_completed(1);
                continue;
            }

            if (!clip_to_fetch)
            {
                work_item_completed(has_no_work ? LocalEvent::WAIT_INFINITE : 10);
                continue;
            }

            assert(requested_frame >= 0);

            fetch_frame(*clip_to_fetch, requested_frame);

            work_item_completed(1);
        }
    } catch (...) {
        assert(false);
        throw;
    }
    return 0;
}

void FrameFetcher::work_item_completed(unsigned wait_time)
{
    _worker_workitem_completed_event.set();
    _worker_waiting_for_work_event.wait(wait_time);
}

void FrameFetcher::fetch_frame(ClipInfo& clip, int n)
{
    int fetch_start = -1;

    { // lock start
        std::lock_guard<std::mutex> lock(_lock);
        if (!clip.frame_cache.empty() && n == clip.cache_frame_start - 1)
        {
            // the frame just below the cached ones (a step back, or working ahead backward): the
            // cache grows downward, the frames above go when it is full
            while (!clip.frame_cache.empty() && (int)clip.frame_cache.size() + 1 > _max_cache_frames)
            {
                TRACE("Removing frame %d from cache", clip.cache_frame_start + (int)clip.frame_cache.size() - 1);
                clip.frame_cache.pop_back();
            }
            if (!clip.frame_cache.empty())
            {
                fetch_start = n; // below the cache: see the end of this function
            }
        }
    } // lock end
    if (fetch_start >= 0)
    {
        PVideoFrame frame = try_get_frame(clip, n);
        if (!frame)
        {
            return;
        }
        std::lock_guard<std::mutex> lock(_lock);
        // only the worker thread changes the cache (an error cleared it)
        if (!clip.frame_cache.empty() && clip.cache_frame_start == n + 1)
        {
            clip.frame_cache.push_front(frame);
        } else {
            clip.frame_cache.clear();
            clip.frame_cache.push_back(frame);
        }
        clip.cache_frame_start = n;
        TRACE("Adding frame %d to cache (below)", n);
        if (_new_frame_callback)
        {
            _new_frame_callback();
        }
        return;
    }

    { // lock start
        std::lock_guard<std::mutex> lock(_lock);
        if (n >= clip.cache_frame_start)
        {
            while (clip.frame_cache.size() > 0 && n - clip.cache_frame_start + 1 > _max_cache_frames)
            {
                TRACE("Removing frame %d from cache", clip.cache_frame_start);
                clip.frame_cache.pop_front();
                clip.cache_frame_start++;
            }
        } else {
            clip.frame_cache.clear();
        }
        if (clip.frame_cache.size() == 0) 
        {
            TRACE("Cache is empty now");
            clip.cache_frame_start = n;
            fetch_start = n;
        } else {
            fetch_start = clip.cache_frame_start + (int)clip.frame_cache.size();
        }
    } // lock end
    
    // sanity check
    assert(fetch_start >= 0);
    assert(n - fetch_start <= _cache_behind);

    while (fetch_start <= n)
    {
#ifdef _DEBUG
        int64_t start_time = us_time();
#endif
        PVideoFrame frame = try_get_frame(clip, fetch_start);
        if (!frame)
        {
            return;
        }
#ifdef _DEBUG
        TRACE("Time elapsed while fetching frame %d: %lld us", n, (long long)(us_time() - start_time));
#endif
        { // lock start
            std::lock_guard<std::mutex> lock(_lock);
            TRACE("Adding frame %d to cache", clip.cache_frame_start + (int)clip.frame_cache.size());
            clip.frame_cache.push_back(frame);
            // under the lock: after set_new_frame_callback(nullptr) it is not called any more
            if (_new_frame_callback)
            {
                _new_frame_callback();
            }
        } // lock end
        fetch_start++;
    }
}

PVideoFrame FrameFetcher::try_get_frame_from_cache(int clip_index, int n)
{
    std::lock_guard<std::mutex> lock(_lock);
    ClipInfo& info = _clips[clip_index];
    int index = n - info.cache_frame_start;
    if (index >= 0 && index < (int)info.frame_cache.size())
    {
        return info.frame_cache[index];
    } else {
        return NULL;
    }
}

void FrameFetcher::set_last_requested_frame(int clip_index, int n, bool set_only_if_larger)
{
    {
        std::lock_guard<std::mutex> lock(_lock);
        ClipInfo& info = _clips[clip_index];
        if (set_only_if_larger && n <= info.last_requested_frame)
        {
            return;
        }
        info.last_requested_frame = n;
    }
    _worker_waiting_for_work_event.set();
}

PVideoFrame FrameFetcher::try_get_frame(ClipInfo& clip, int n)
{
    assert(clip.error_msg.empty());
    assert(n >= 0 && n < clip.vi.num_frames);
    PVideoFrame frame = NULL;
    
    try
    {
        frame = clip.clip->GetFrame(n, _env);
    } catch (AvisynthError& ex) {
        std::lock_guard<std::mutex> lock(_lock);
        clip.error_msg.assign(ex.msg);
        clip.frame_cache.clear();
        frame = NULL;
    }
    return frame;
}

void FrameFetcher::invoke_in_worker_thread(function<void (void)> func)
{
    bool completed = false;
    bool stub_set = false;
    auto function_stub = [&func, &completed] {
        func();
        completed = true;
    };
    while (!completed)
    {
        { // lock start
            std::lock_guard<std::mutex> lock(_lock);
            if (!_worker_callback)
            {
                if (completed) 
                {
                    break;
                }
                assert(!stub_set);
                _worker_callback = function_stub;
                stub_set = true;
                _worker_waiting_for_work_event.set();
            }
        } // lock end
        wait_for_work_item_complete();
    }
}

void FrameFetcher::wait_for_work_item_complete()
{
    _worker_workitem_completed_event.wait_and_reset();
}

bool FrameFetcher::is_valid_clip_index(int index)
{
    return index >= 0 && index < (int)_clips.size();
}

bool FrameFetcher::GetParity(int clip_index, int n)
{
    assert(clip_index >= 0 && clip_index < (int)_clips.size());
    ClipInfo& clip = _clips[clip_index];
    bool result;
    invoke_in_worker_thread([&clip, &result, n] {
        result = clip.clip->GetParity(n);
    });
    return result;
}

void FrameFetcher::GetAudio(int clip_index, void* buf, int64_t start, int64_t count, IScriptEnvironment* env)
{
    assert(env == _env);
    assert(clip_index >= 0 && clip_index < (int)_clips.size());
    ClipInfo& clip = _clips[clip_index];
    string error_msg;
    invoke_in_worker_thread([&clip, buf, start, count, env, &error_msg] {
        try
        {
            clip.clip->GetAudio(buf, start, count, env);
        } catch (AvisynthError& e) {
            error_msg.assign(e.msg);
        }
    });
    if (!error_msg.empty())
    {
        env->ThrowError(error_msg.c_str());
    }
}

const VideoInfo& FrameFetcher::GetVideoInfo(int clip_index)
{
    assert(clip_index >= 0 && clip_index < (int)_clips.size());
    ClipInfo& clip = _clips[clip_index];
    return clip.vi;
}

void FrameFetcher::update_direction(ClipInfo& clip, int n, bool miss)
{
    const int previous = clip.previous_request;
    clip.previous_request = n;
    clip.paused = false;
    if (previous < 0 || n == previous)
    {
        return;
    }
    const int step = n - previous;
    // a larger step is a seek: the work ahead goes forward again (as before)
    const int seek_step = max(_max_cache_frames, 4);
    if (step > seek_step || step < -seek_step)
    {
        clip.direction = 1;
        clip.direction_votes = 0;
        return;
    }
    const int direction = step > 0 ? 1 : -1;
    if (direction == clip.direction)
    {
        clip.direction_votes = 0;
        return;
    }
    if (++clip.direction_votes >= 2)
    {
        TRACE("Working ahead %s", direction > 0 ? "forward" : "backward");
        clip.direction = direction;
        clip.direction_votes = 0;
    } else if (miss) {
        // the first step the other way: the frames ahead in the old direction are of no use now
        clip.paused = true;
    }
}

PVideoFrame FrameFetcher::GetFrame(int clip_index, int n, IScriptEnvironment* env)
{
    assert(env == _env);
    assert(clip_index >= 0 && clip_index < (int)_clips.size());
    bool already_set_fetching_flag = false;
    bool direction_updated = false;
    while (true)
    {
        { // lock start
            std::lock_guard<std::mutex> lock(_lock);
            if (_shutdown)
            {
                env->ThrowError("FrameFetcher: Already shut down!");
            }
            ClipInfo& clip = _clips[clip_index];
            if (!clip.error_msg.empty())
            {
                env->ThrowError(clip.error_msg.c_str());
            }
            const bool cached = n >= clip.cache_frame_start && n < clip.cache_frame_start + (int)clip.frame_cache.size();
            if (!direction_updated)
            {
                update_direction(clip, n, !cached);
                direction_updated = true;
            }
            if (cached)
            {
                clip.last_requested_frame = n;
                if (already_set_fetching_flag)
                {
                    _fetch_info.is_fetching = false;
                }
                return clip.frame_cache.at(n - clip.cache_frame_start);
            }
            if (!_fetch_info.is_fetching)
            {
                assert(!already_set_fetching_flag);
                _fetch_info.is_fetching = true;
                _fetch_info.clip_index = clip_index;
                _fetch_info.frame_number = n;
                already_set_fetching_flag = true;
                _worker_waiting_for_work_event.set();
            }
        } // lock end
        wait_for_work_item_complete();
    }
}


FrameFetcher::FrameFetcher(const PClip clips[], int max_cache_frames, int cache_behind, IScriptEnvironment* env)
    : _max_cache_frames(max_cache_frames <= cache_behind ? cache_behind + 1 : max_cache_frames),  
      _cache_behind(cache_behind),
      _env(env),
      _clips(),
      _lock(),
      _worker_callback(),
      _worker_workitem_completed_event(true),
      _worker_waiting_for_work_event(false),

      _shutdown(false)
{
    if (_max_cache_frames <= 0)
    {
        env->ThrowError("FrameFetcher: max_cache_frames must be greater than 0.");
    }

    if (_cache_behind < 0)
    {
        env->ThrowError("FrameFetcher: cache_behind must be greater than or equal to 0.");
    }

    memset(&_fetch_info, 0, sizeof(_fetch_info));


    int i = 0;
    while (clips[i])
    {
        _clips.push_back(ClipInfo(clips[i]));
        i++;
    }
    if (_clips.size() == 0)
    {
        env->ThrowError("FrameFetcher: Unexpected exception: No input clip.");
    }
    try
    {
        _worker_thread = std::thread(&FrameFetcher::thread_proc, this);
    } catch (const std::system_error&) {
        env->ThrowError("FrameFetcher: Can't start worker thread.");
    }
}

void FrameFetcher::set_new_frame_callback(std::function<void (void)> callback)
{
    std::lock_guard<std::mutex> lock(_lock);
    _new_frame_callback = callback;
}

void FrameFetcher::signal_shutdown()
{
    _shutdown = true;
    _worker_waiting_for_work_event.set();
    _worker_workitem_completed_event.set();
}

FrameFetcher::~FrameFetcher()
{
    signal_shutdown();
    if (_worker_thread.joinable())
    {
        _worker_thread.join();
    }
    _env = NULL;
}