#pragma once

#include "MP_Pipeline.def.h"
#include "GenericVideoFilter2.h"
#include "NetLocalAgent.h"
#include "NetRemoteSession.h"
#include "RemoteConfig.h"
#include "slave_common.h"

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

static const char* SCRIPT_SPLITTER_PATTERN = "^(\\s*### ###\\s*)$";



class MP_Pipeline : public GenericVideoFilter2, MP_Pipeline_parameter_storage_t
{
public:
    MP_Pipeline(const MP_Pipeline_parameter_storage_t& o, IScriptEnvironment* env);
    virtual ~MP_Pipeline();
private:
    void create_pipeline(IScriptEnvironment* env);

    void create_branch(char* script, char* next_script, int* slave_count, int block_number,
        const std::vector<NetRemoteSession*>& remote, bool net, IScriptEnvironment* env);
    void create_pipeline_finish(char* script, IScriptEnvironment* env);

    // finds the blocks with ### remote (before any slave starts: a local block serves over TCP
    // when a remote block may read its clips)
    void scan_remote_blocks(IScriptEnvironment* env);
    // whether the clips of the local block are read on another machine (or MPP_TRANSPORT=tcp):
    // then it serves them over TCP
    bool block_serves_network(int block_number, const char* script) const;
    // the master's agent for its local slaves serving over TCP
    void ensure_local_agent(IScriptEnvironment* env);

    // remote: the block runs on an agent's machine (### remote); net: a local block serving over
    // TCP
    void prepare_slave(slave_create_params* params, bool remote, bool net, IScriptEnvironment* env);

    // the sessions of the block's "### remote" hosts (connected on first use), empty: a local block
    std::vector<NetRemoteSession*> remote_sessions_for_block(const char* script, int block_number, IScriptEnvironment* env);
    // starts the slave of a block, locally or through the remote session; port: its server id;
    // net: a local slave serving over TCP
    void start_block_slave(slave_create_params* params, NetRemoteSession* remote, bool net, int* port, IScriptEnvironment* env);

    // the script call of the client reading the clips of the block served on port
    std::string client_call(int port) const;
    // a new slave runs: its server can be reached (network transport)
    void slave_started(int port, platform::ChildInput* input);
    // stops the agent and the slaves (failure or end)
    void stop_slaves(bool kill);

    char _instance_id[100];
    // the network transport (MPP_TRANSPORT=tcp): the hops go over TCP on 127.0.0.1, the agent
    // hands the connections over to the slaves; null: shared memory
    std::unique_ptr<NetLocalAgent> _agent;
    std::string _net_token;
    bool _all_tcp; // MPP_TRANSPORT=tcp
    // the local blocks serving over TCP (by server id): a remote slave reading them gets a
    // connection the master opens (reverse, see NetRemoteSession::open_reverse)
    std::set<int> _local_net_servers;
    // ### remote per block (1-based; [0] unused)
    std::vector<bool> _remote_blocks;
    // ### remote: the sessions per agent ("host:port"), and where the clients of the remote
    // blocks connect to (by server id)
    std::unique_ptr<IniFile> _remote_config;
    std::map<std::string, std::unique_ptr<NetRemoteSession> > _remote_sessions;
    struct ClientTarget
    {
        std::string host;
        int agent_port;
        std::string session;
        std::string token;
    };
    std::map<int, ClientTarget> _client_targets;
    // the slave processes; destroyed (killed) on failure, released at a normal end
    std::unique_ptr<platform::ChildProcessGroup> _slaves;
    // the slaves' stdin: they run while these are kept, closing them tells the slaves to exit
    std::vector<std::unique_ptr<platform::ChildInput> > _slave_inputs;
};
