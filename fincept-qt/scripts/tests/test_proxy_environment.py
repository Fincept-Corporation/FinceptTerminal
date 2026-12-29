"""The terminal hands its proxy setting to the scripts in HTTPS_PROXY, HTTP_PROXY and NO_PROXY
(src/core/net/ProxyConfig). Every HTTP library they use has to follow it: some do by themselves, aiohttp and
ccxt only when told. A tiny server on this computer plays the proxy; nothing leaves it."""
import ast
import asyncio
import socket
import sys
import threading
from pathlib import Path

import pytest

SCRIPTS = Path(__file__).resolve().parents[1]
URL = "https://proxy-test.invalid/x"  # a name that exists nowhere


class Proxy:
    """Notes the first line of what it is asked, and refuses."""

    def __init__(self):
        self.asked = []
        self.server = socket.create_server(("127.0.0.1", 0))
        self.address = f"http://us%40er:p%3Aw@127.0.0.1:{self.server.getsockname()[1]}"
        threading.Thread(target=self._serve, daemon=True).start()

    def _serve(self):
        while True:
            try:
                peer, _ = self.server.accept()
            except OSError:
                return
            with peer:
                peer.settimeout(5)
                try:
                    self.asked.append(peer.recv(4096).split(b"\r\n", 1)[0].decode("latin1"))
                    peer.sendall(b"HTTP/1.1 502 Bad Gateway\r\nContent-Length: 0\r\nConnection: close\r\n\r\n")
                except OSError:
                    pass


@pytest.fixture
def proxy(monkeypatch):
    for name in ("HTTPS_PROXY", "HTTP_PROXY", "ALL_PROXY", "NO_PROXY"):
        monkeypatch.delenv(name, raising=False)
        monkeypatch.delenv(name.lower(), raising=False)
    p = Proxy()
    monkeypatch.setenv("HTTPS_PROXY", p.address)
    monkeypatch.setenv("HTTP_PROXY", p.address)
    yield p
    p.server.close()


def with_requests():
    requests = pytest.importorskip("requests")
    requests.get(URL, timeout=5)


def with_urllib():
    import urllib.request
    urllib.request.urlopen(URL, timeout=5)


def with_curl_cffi():  # Yahoo Finance
    requests = pytest.importorskip("curl_cffi.requests")
    requests.Session(impersonate="chrome").get(URL, timeout=5)


def with_httpx():
    httpx = pytest.importorskip("httpx")
    httpx.get(URL, timeout=5)


def with_aiohttp():
    aiohttp = pytest.importorskip("aiohttp")

    async def go():
        async with aiohttp.ClientSession(trust_env=True, timeout=aiohttp.ClientTimeout(total=5)) as session:
            async with session.get(URL):
                pass
    asyncio.run(go())


def with_ccxt():
    pytest.importorskip("ccxt")
    sys.path.insert(0, str(SCRIPTS / "exchange"))
    try:
        from exchange_client import make_exchange
        make_exchange("kraken", timeout_ms=5000).fetch(URL)
    finally:
        sys.path.remove(str(SCRIPTS / "exchange"))


LIBRARIES = [with_requests, with_urllib, with_curl_cffi, with_httpx, with_aiohttp, with_ccxt]


@pytest.mark.parametrize("fetch", LIBRARIES, ids=lambda f: f.__name__[5:])
def test_goes_through_the_proxy(proxy, monkeypatch, fetch):
    monkeypatch.setenv("NO_PROXY", "localhost,127.0.0.1,::1")
    with pytest.raises(Exception):
        fetch()
    assert proxy.asked and proxy.asked[0].startswith("CONNECT proxy-test.invalid:443")


@pytest.mark.parametrize("exceptions", ["*", "localhost,.invalid"])
@pytest.mark.parametrize("fetch", LIBRARIES, ids=lambda f: f.__name__[5:])
def test_goes_directly_where_it_should(proxy, monkeypatch, fetch, exceptions):
    monkeypatch.setenv("NO_PROXY", exceptions)
    with pytest.raises(Exception):
        fetch()  # the name exists nowhere
    assert proxy.asked == []


def calls(path):
    tree = ast.parse(path.read_text(encoding="utf-8-sig"), str(path))
    return [n for n in ast.walk(tree) if isinstance(n, ast.Call)]


def test_no_session_forgets_the_proxy():
    """aiohttp.ClientSession(...) without trust_env=True connects directly, whatever the user has set."""
    forgetful = []
    for path in SCRIPTS.rglob("*.py"):
        if {"tests", "__pycache__", ".venv"} & set(path.parts) or "ClientSession" not in path.read_text(
                encoding="utf-8", errors="replace"):
            continue
        for call in calls(path):
            name = call.func.attr if isinstance(call.func, ast.Attribute) else getattr(call.func, "id", "")
            told = any(k.arg == "trust_env" and getattr(k.value, "value", None) is True for k in call.keywords)
            if name == "ClientSession" and not told:
                forgetful.append(f"{path.relative_to(SCRIPTS)}:{call.lineno}")
    assert forgetful == []


def test_no_exchange_forgets_the_proxy():
    """The same for ccxt: requests_trust_env, in ccxt.pro aiohttp_trust_env."""
    for name, flag in (("exchange_client", "requests_trust_env"), ("exchange_daemon", "requests_trust_env"),
                       ("ws_stream", "aiohttp_trust_env")):
        text = (SCRIPTS / "exchange" / f"{name}.py").read_text(encoding="utf-8")
        assert text.count("exchange_class(") == text.count(f'"{flag}": True') == 1, name
