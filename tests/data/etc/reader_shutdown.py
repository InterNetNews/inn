"""Keep the reader alive until the test client sees EOF."""

import sys
import threading

import nnrpd


def wait_for_client():
    signal = open("client-eof", "rb")
    signal.read(1)
    signal.close()


class Auth:
    def authenticate(self, attrs):
        threading.Thread(target=wait_for_client).start()
        sys.stdout.write("buffered hook output")
        return (481, "denied")


nnrpd.set_auth_hook(Auth())
