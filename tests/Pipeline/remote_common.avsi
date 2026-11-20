# the agents of the remote scenarios: REMOTE_HOST and REMOTE_HOST2 in _config.avsi
# ("127.0.0.1:port"), written by the runner when it started its two test agents; without them the
# scenario is skipped
function RemoteHost()
{
  try { h = REMOTE_HOST } catch (e) { h = "" }
  Assert(h != "", "SKIP: no test agent (REMOTE_HOST)")
  return h
}
function RemoteHost2()
{
  try { h = REMOTE_HOST2 } catch (e) { h = "" }
  Assert(h != "", "SKIP: no second test agent (REMOTE_HOST2)")
  return h
}
