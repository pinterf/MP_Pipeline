
#pragma once

/*************************
 * Script generated code *
 *     Do not modify     *
 *************************/

#include <stddef.h>
#include "avisynth.h"

static const char* NETSERVER_AVS_PARAMS = "csi[aux_clips]c*[max_cache_frames]i[cache_behind]i[props]b[audio]b";

typedef struct _NETSERVER_RAW_ARGS
{
    AVSValue child, instance_key, port, aux_clips, max_cache_frames, cache_behind, props, audio;
} NETSERVER_RAW_ARGS;

#define NETSERVER_ARG_INDEX(name) (offsetof(NETSERVER_RAW_ARGS, name) / sizeof(AVSValue))

#define NETSERVER_ARG(name) args[NETSERVER_ARG_INDEX(name)]

class NetServer_parameter_storage_t
{
protected:

    const char* _instance_key; 
    int _port; 
    int _max_cache_frames; 
    int _cache_behind; 
    bool _props; 
    bool _audio; 

public:

    NetServer_parameter_storage_t(const NetServer_parameter_storage_t& o)
    {
        _instance_key = o._instance_key; 
        _port = o._port; 
        _max_cache_frames = o._max_cache_frames; 
        _cache_behind = o._cache_behind; 
        _props = o._props; 
        _audio = o._audio; 
    }

    NetServer_parameter_storage_t( const char* instance_key, int port, int max_cache_frames, int cache_behind, bool props, bool audio )
    {
        _instance_key = instance_key; 
        _port = port; 
        _max_cache_frames = max_cache_frames; 
        _cache_behind = cache_behind; 
        _props = props; 
        _audio = audio; 
    }

    NetServer_parameter_storage_t( AVSValue args )
    {
        _instance_key = NETSERVER_ARG(instance_key).AsString();
        _port = NETSERVER_ARG(port).AsInt();
        _max_cache_frames = NETSERVER_ARG(max_cache_frames).AsInt(1);
        _cache_behind = NETSERVER_ARG(cache_behind).AsInt(0);
        _props = NETSERVER_ARG(props).AsBool(true);
        _audio = NETSERVER_ARG(audio).AsBool(true);
    }
};

#define NETSERVER_CREATE_CLASS(klass) new klass( child, aux_clips, NetServer_parameter_storage_t( instance_key, port, max_cache_frames, cache_behind, props, audio ) )

#ifdef NETSERVER_SIMPLE_MACRO_NAME

#ifdef SIMPLE_MACRO_NAME
#error Simple macro name has already been defined for SIMPLE_MACRO_NAME
#endif

#define SIMPLE_MACRO_NAME NetServer

#define ARG NETSERVER_ARG

#define CREATE_CLASS NETSERVER_CREATE_CLASS

#endif

#ifdef NETSERVER_IMPLEMENTATION

AVSValue __cdecl Create_NetServer(AVSValue args, void* user_data, IScriptEnvironment* env);

void Register_NetServer(IScriptEnvironment* env, void* user_data=NULL)
{
    env->AddFunction("MPP_NetServer", 
        NETSERVER_AVS_PARAMS,
        Create_NetServer,
        user_data);
}

#else

void Register_NetServer(IScriptEnvironment* env, void* user_data=NULL);

#endif

