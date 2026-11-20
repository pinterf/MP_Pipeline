# the agent of the remote scenarios: REMOTE_HOST in _config.avsi ("127.0.0.1:port"), written by the
# runner when it started a test agent; without it the scenario is skipped
function RemoteHost()
{
  try { h = REMOTE_HOST } catch (e) { h = "" }
  Assert(h != "", "SKIP: no test agent (REMOTE_HOST)")
  return h
}
