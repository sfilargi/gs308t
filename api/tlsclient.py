"""TLS client side for the tests: trusts only the certificate the server made for itself."""
import os, socket, ssl
def context(d, **k):
    c = ssl.create_default_context(cadata=open(os.path.join(d, "tls.crt"), "rb").read())
    c.verify_flags &= ~getattr(ssl, "VERIFY_X509_STRICT", 0)        # no authority key id in a self-signed certificate
    return c
def connect(d, port, ctx=None, name="gs308t", source="127.0.0.1"):
    s = socket.create_connection(("127.0.0.1", port), source_address=(source, 0)); s.settimeout(15)
    return (ctx or context(d)).wrap_socket(s, server_hostname=name)
