"""client mode against real dedicated servers

set PYTTD_TEST_SERVER to one or more OpenTTD binaries (official builds or dedicated servers, separated by os.pathsep), e.g. those engine/tools/build.py --server makes. The client runs in a subprocess (this process already has its engine) and picks the engine matching each server's version by itself; engines other than the installed one come from $PYTTD_ENGINE_INDEX (e.g. engine/dist), as from PyPI
"""

import os
import socket
import subprocess
import sys
import textwrap
import time

import pytest

SERVERS = [s for s in os.environ.get("PYTTD_TEST_SERVER", "").split(os.pathsep) if s]
pytestmark = pytest.mark.skipif(not SERVERS, reason="set PYTTD_TEST_SERVER to OpenTTD binaries")

CLIENT = textwrap.dedent("""
    import sys, pyttd
    info = pyttd.server.query(sys.argv[1])
    assert info.dedicated and info.map_size[0] > 0, info
    game = pyttd.Game.join(sys.argv[1], name="pyttd-test")
    assert pyttd.engines.current() == info.revision, (pyttd.engines.current(), info.revision)
    agent = game.create_agent()
    api = agent.api
    assert api.AICompany.ResolveCompanyID(api.AICompany.COMPANY_SELF) == agent.company

    # commands go to the server and wait for the slot; failures fail as for an AI
    assert api.AICompany.SetName("Python Transport MP")
    assert api.AICompany.GetName(agent.company) == "Python Transport MP"
    assert not api.AIRoad.BuildRoad(api.AIMap.GetTileIndex(1, 1), api.AIMap.GetTileIndex(5, 7))

    # test mode is local
    town = max(api.AITownList(), key=api.AITown.GetPopulation)
    center = api.AITown.GetLocation(town)
    api.AIRoad.SetCurrentRoadType(api.AIRoad.ROADTYPE_ROAD)
    with api.AITestMode(), api.AIAccounting() as acc:
        api.AIRoad.BuildRoad(center + api.AIMap.GetTileIndex(10, 10), center + api.AIMap.GetTileIndex(10, 16))

    sign = api.AISign.BuildSign(center, "hello")
    for i in range(3):
        assert api.AISign.SetName(sign, f"count {i}")
    assert api.AISign.RemoveSign(sign)

    game.step(150)
    kinds = []
    while api.AIEventController.IsEventWaiting():
        kinds.append(type(api.AIEventController.GetNextEvent()).__name__)
    assert "AIEventCompanyRenamed" in kinds, kinds
    game.quit()
    print("client ok", info.revision)
""")


def _free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


@pytest.mark.parametrize("binary", SERVERS)
def test_join_server(tmp_path, binary):
    port = _free_port()
    server = subprocess.Popen([binary, "-D", f"127.0.0.1:{port}", "-g", "-G", "42", "-x", "-c", str(tmp_path / "server.cfg")], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        deadline = time.monotonic() + 60
        while True:
            try:
                socket.create_connection(("127.0.0.1", port), timeout=1).close()
                break
            except OSError:
                if time.monotonic() > deadline or server.poll() is not None:
                    pytest.fail("dedicated server did not start")
                time.sleep(0.2)
        env = {**os.environ, "PYTTD_HOME": str(tmp_path / "client")}
        result = subprocess.run([sys.executable, "-c", CLIENT, f"127.0.0.1:{port}"], env=env, capture_output=True, text=True, timeout=300)
        assert result.returncode == 0, result.stdout + result.stderr
        assert "client ok" in result.stdout
    finally:
        server.terminate()
        server.wait(timeout=30)
