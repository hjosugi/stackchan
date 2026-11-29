"""Exercise the push CLI against a private, temporary ntfy server on loopback."""
import argparse
import json
import os
from pathlib import Path
import re
import secrets
import socket
import ssl
import subprocess
import tempfile
import time
from urllib.error import HTTPError, URLError
from urllib.request import Request, urlopen


def check(broker, folder):
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    origin = f"https://127.0.0.1:{port}"
    cert, key = folder / "cert.pem", folder / "key.pem"
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes",
                    "-keyout", key, "-out", cert, "-days", "1", "-subj", "/CN=localhost",
                    "-addext", "subjectAltName=IP:127.0.0.1"], check=True, capture_output=True)
    config = folder / "server.yml"
    config.write_text(f'base-url: "{origin}"\nlisten-http: "-"\nlisten-https: "127.0.0.1:{port}"\n'
                      f'cert-file: "{cert}"\nkey-file: "{key}"\nauth-file: "{folder}/users.db"\n'
                      f'auth-default-access: "deny-all"\ncache-file: "{folder}/cache.db"\n')
    env = dict(os.environ, NTFY_AUTH_FILE=str(folder / "users.db"), NTFY_AUTH_DEFAULT_ACCESS="deny-all")
    tls = ssl.create_default_context(cafile=cert)

    def get(path, token=None):
        request = Request(origin + path, headers={"Authorization": "Bearer " + token} if token else {})
        with urlopen(request, context=tls, timeout=3) as response:
            return response.read()

    server = subprocess.Popen([broker, "serve", "--config", config], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        for _ in range(50):
            try:
                get("/v1/health")
                break
            except URLError:
                time.sleep(0.1)
        else:
            raise RuntimeError("local HTTPS broker did not start")
        tokens = {}
        for name, access in [("writer", "write-only"), ("reader", "read-only")]:
            subprocess.run([broker, "user", "add", name], check=True, capture_output=True,
                           env={**env, "NTFY_PASSWORD": secrets.token_urlsafe(24)})
            subprocess.run([broker, "access", name, "stackchan-test", access], env=env, check=True, capture_output=True)
            result = subprocess.run([broker, "token", "add", name], env=env, check=True,
                                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            tokens[name] = re.search(r"tk_[A-Za-z0-9]+", result.stdout)[0]
        subprocess.run(["node", Path(__file__).resolve().parents[1] / "pc/stackchan-mcp/push.ts", "test"],
                       env={**env, "STACKCHAN_NTFY_URL": origin + "/stackchan-test",
                            "STACKCHAN_NTFY_TOKEN": tokens["writer"], "NODE_EXTRA_CA_CERTS": str(cert)},
                       check=True, timeout=15)
        path = "/stackchan-test/json?poll=1"
        for token in [None, tokens["writer"]]:
            try:
                get(path, token)
            except HTTPError as error:
                assert error.code in (401, 403)
            else:
                raise AssertionError("unauthorized subscriber could read the notice")
        notice = json.loads(get(path, tokens["reader"]))
        assert notice["title"] == "StackChan" and notice["message"] == "StackChan の通知を受信できました。"
        print("Local ntfy HTTPS publish, authenticated subscription and denied reads passed")
    finally:
        server.terminate()
        server.wait(timeout=10)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ntfy", default="ntfy", help="path to the ntfy executable")
    with tempfile.TemporaryDirectory(prefix="stackchan-push-") as directory:
        check(parser.parse_args().ntfy, Path(directory))
