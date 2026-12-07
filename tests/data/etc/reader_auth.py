"""Authentication hook for the nnrpd login tests."""

import nnrpd


class Auth:
    def authenticate(self, attrs):
        user = "reader".encode("ascii")
        password = "test-password".encode("ascii")
        if attrs["user"][:] == user and attrs["pass"][:] == password:
            return (281, "ok")
        return (481, "denied")


nnrpd.set_auth_hook(Auth())
