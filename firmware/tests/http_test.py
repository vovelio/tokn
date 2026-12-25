"""Real sockets and signatures, using only the public T01 fixtures."""
import hmac
from http.client import HTTPConnection
import json
from pathlib import Path
import subprocess
import sys
import unittest

KEY = bytes(range(32))
DESKTOP = (Path(__file__).resolve().parents[2] / "examples/desktop.json").read_bytes()


class HTTP(unittest.TestCase):
    def setUp(self):
        server = subprocess.Popen([sys.argv[1]] + (["pair"] if self._testMethodName.startswith("test_pair") else []), stdout=subprocess.PIPE)
        self.addCleanup(server.stdout.close)
        self.addCleanup(server.wait, timeout=3)
        self.addCleanup(server.terminate)
        self.port = int(server.stdout.readline())

    def request(self, data=None, sig=None, content="application/json", extra=()):
        c = HTTPConnection("127.0.0.1", self.port, timeout=3)
        try:
            if data is None:
                c.request("GET", "/v1/boot")
            else:
                c.putrequest("POST", "/v1/state")
                c.putheader("Content-Type", content)
                c.putheader("Content-Length", str(len(data)))
                c.putheader("X-TOKN-Signature", sig or hmac.digest(KEY, data, "sha256").hex())
                for k, v in extra:
                    c.putheader(k, v)
                c.endheaders()
                c.send(data)
            with c.getresponse() as r:
                return r.status, r.read()
        finally:
            c.close()

    def key(self, code="12345678", source="desktop", origin="http://tokn.local"):
        c = HTTPConnection("127.0.0.1", self.port, timeout=3)
        c.request("POST", "/key", f"code={code}&key={source}", {
            "Host": "tokn.local", "Origin": origin,
            "Content-Type": "application/x-www-form-urlencoded"})
        with c.getresponse() as r:
            return r.status, r.read()

    def test_closed(self):
        self.assertEqual(self.key()[0], 403)

    def test_pair_download(self):
        self.assertEqual(self.key(origin="http://wrong.invalid")[0], 400)
        self.assertEqual(self.key(code="00000000")[0], 403)
        self.assertEqual(self.key(), (200, KEY))
        self.assertEqual(self.key()[0], 403)
        self.assertEqual(self.request()[0], 200)

    def test_pair_laptop(self):
        self.assertEqual(self.key(source="laptop"), (200, bytes(range(32,64))))

    def test_pair_limit(self):
        for _ in range(3):
            self.assertEqual(self.key(code="00000000")[0], 403)
        self.assertEqual(self.key()[0], 403)

    def test_wire(self):
        status, body = self.request()
        self.assertEqual(status, 200)
        self.assertEqual(json.loads(body)["boot_id"], json.loads(DESKTOP)["boot_id"])
        signature = hmac.digest(KEY, DESKTOP, "sha256").hex()
        self.assertEqual(self.request(DESKTOP+b" ", signature)[0], 401)
        self.assertEqual(self.request(DESKTOP, signature.upper())[0], 401)
        self.assertEqual(self.request(DESKTOP, content="text/plain")[0], 400)
        for k, v, code in [("Content-Length","633",400),("Transfer-Encoding","chunked",400),
                           ("X-TOKN-Signature",signature,401)]:
            self.assertEqual(self.request(DESKTOP, extra=[(k,v)])[0], code)
        self.assertEqual(self.request(DESKTOP.ljust(4097))[0], 413)
        self.assertEqual(self.request(DESKTOP.ljust(4096), content="application/json; charset=UTF-8"), (204,b""))
        self.assertEqual(self.request(DESKTOP)[0], 409)

    def test_schema(self):
        d = json.loads(DESKTOP)
        s, q = d["sessions"][0], d["quotas"][0]
        for fields in [dict(v=True),dict(seq=0),dict(seq=1.5),dict(extra=1),
                       dict(sessions=[s,s]),dict(sessions=[dict(s,tokens=True)]),
                       dict(sessions=[dict(s,model="я"*25)]),dict(sessions=[1]),
                       dict(quotas=[q]*9),dict(quotas=[dict(q,used_pct=101)]),
                       dict(quotas=[dict(q,observed_at=d["sent_at"]+1)]),
                       dict(balances=d["balances"]*3)]:
            with self.subTest(fields=fields):
                self.assertEqual(self.request(json.dumps(dict(d,**fields)).encode())[0],400)
        for raw in [b"{",b"\xff",DESKTOP+b"\x00",DESKTOP+b"{}",
                    DESKTOP.replace(b'"v":',b'"v":1,"v":'), b"["*4096]:
            self.assertEqual(self.request(raw)[0],400)
        self.assertEqual(self.request(DESKTOP)[0],204)
        self.assertEqual(self.request(json.dumps(dict(d,seq=2**64-1)).encode())[0],204)
        self.assertEqual(self.request(DESKTOP)[0],409)


if __name__ == "__main__":
    unittest.main(argv=sys.argv[:1])
