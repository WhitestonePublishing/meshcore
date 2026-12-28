"""Minimal SMTP server with implicit TLS for the integration test."""
import base64, os, socketserver, ssl, subprocess, tempfile, threading


def make_cert(host="localhost"):
    d = tempfile.mkdtemp()
    crt, key = os.path.join(d, "crt.pem"), os.path.join(d, "key.pem")
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "2", "-subj", "/CN=" + host,
                    "-addext", "subjectAltName=DNS:" + host, "-keyout", key, "-out", crt], check=True, capture_output=True)
    return crt, key


class Server(socketserver.ThreadingTCPServer):
    allow_reuse_address = daemon_threads = True

    def __init__(self, crt, key, user, password, auth="PLAIN LOGIN"):
        super().__init__(("127.0.0.1", 0), Handler)
        self.ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        self.ctx.load_cert_chain(crt, key)
        self.user, self.password, self.auth = user, password, auth
        self.mails, self.logins, self.busy = [], 0, False
        self.port = self.server_address[1]
        threading.Thread(target=self.serve_forever, daemon=True).start()


class Handler(socketserver.BaseRequestHandler):
    def handle(self):
        srv = self.server
        try: s = srv.ctx.wrap_socket(self.request, server_side=True)
        except (ssl.SSLError, OSError): return
        f = s.makefile("rwb", buffering=0)
        say = lambda t: f.write(t.encode() + b"\r\n")
        line = lambda: f.readline().decode().rstrip("\r\n")
        b64 = lambda t: base64.b64decode(t).decode()
        if srv.busy: return say("421 try later")
        say("220 test ESMTP")
        ok, sender, to = False, None, None
        while True:
            l = line(); u = l.upper()
            if not l: return
            if u.startswith("EHLO"):
                f.write(("250-test\r\n250-SIZE 1000000\r\n250-AUTH %s\r\n250 8BITMIME\r\n" % srv.auth).encode())
            elif u.startswith("AUTH"):
                srv.logins += 1
                if u.startswith("AUTH PLAIN"): _, user, pw = b64(l[11:]).split("\0")
                else:
                    say("334 VXNlcm5hbWU6"); user = b64(line()); say("334 UGFzc3dvcmQ6"); pw = b64(line())
                ok = (user, pw) == (srv.user, srv.password)
                say("235 ok" if ok else "535 authentication failed")
            elif u.startswith("MAIL"): sender = l; say("250 ok" if ok else "530 login first")
            elif u.startswith("RCPT"):
                to = l
                say("550 no such user" if "<unbekannt@" in l else "451 greylisted" if "<spaeter@" in l else "250 ok")
            elif u == "DATA":
                say("354 go"); data = []
                while (x := line()) != ".": data.append(x)
                srv.mails.append((sender, to, "\n".join(data))); say("250 queued")
            elif u == "QUIT": return say("221 bye")
            else: say("500 what")
