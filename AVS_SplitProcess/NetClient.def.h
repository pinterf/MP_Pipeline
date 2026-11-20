
#pragma once

/*************************
 * Script generated code *
 *     Do not modify     *
 *************************/

#include <stddef.h>
#include "avisynth.h"

static const char* NETCLIENT_AVS_PARAMS = "sisiss[clip_index]i";

typedef struct _NETCLIENT_RAW_ARGS
{
    AVSValue instance_key, port, host, agent_port, session, token, clip_index;
} NETCLIENT_RAW_ARGS;

#define NETCLIENT_ARG_INDEX(name) (offsetof(NETCLIENT_RAW_ARGS, name) / sizeof(AVSValue))

#define NETCLIENT_ARG(name) args[NETCLIENT_ARG_INDEX(name)]

class NetClient_parameter_storage_t
{
protected:

    const char* _instance_key; 
    int _port; 
    const char* _host; 
    int _agent_port; 
    const char* _session; 
    const char* _token; 
    int _clip_index; 

public:

    NetClient_parameter_storage_t(const NetClient_parameter_storage_t& o)
    {
        _instance_key = o._instance_key; 
        _port = o._port; 
        _host = o._host; 
        _agent_port = o._agent_port; 
        _session = o._session; 
        _token = o._token; 
        _clip_index = o._clip_index; 
    }

    NetClient_parameter_storage_t( const char* instance_key, int port, const char* host, int agent_port, const char* session, const char* token, int clip_index )
    {
        _instance_key = instance_key; 
        _port = port; 
        _host = host; 
        _agent_port = agent_port; 
        _session = session; 
        _token = token; 
        _clip_index = clip_index; 
    }

    NetClient_parameter_storage_t( AVSValue args )
    {
        _instance_key = NETCLIENT_ARG(instance_key).AsString();
        _port = NETCLIENT_ARG(port).AsInt();
        _host = NETCLIENT_ARG(host).AsString();
        _agent_port = NETCLIENT_ARG(agent_port).AsInt();
        _session = NETCLIENT_ARG(session).AsString();
        _token = NETCLIENT_ARG(token).AsString();
        _clip_index = NETCLIENT_ARG(clip_index).AsInt(0);
    }
};

#define NETCLIENT_CREATE_CLASS(klass) new klass( NetClient_parameter_storage_t( instance_key, port, host, agent_port, session, token, clip_index ) )

#ifdef NETCLIENT_SIMPLE_MACRO_NAME

#ifdef SIMPLE_MACRO_NAME
#error Simple macro name has already been defined for SIMPLE_MACRO_NAME
#endif

#define SIMPLE_MACRO_NAME NetClient

#define ARG NETCLIENT_ARG

#define CREATE_CLASS NETCLIENT_CREATE_CLASS

#endif

#ifdef NETCLIENT_IMPLEMENTATION

AVSValue __cdecl Create_NetClient(AVSValue args, void* user_data, IScriptEnvironment* env);

void Register_NetClient(IScriptEnvironment* env, void* user_data=NULL)
{
    env->AddFunction("MPP_NetClient", 
        NETCLIENT_AVS_PARAMS,
        Create_NetClient,
        user_data);
}

#else

void Register_NetClient(IScriptEnvironment* env, void* user_data=NULL);

#endif

