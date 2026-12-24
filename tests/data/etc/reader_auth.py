"""Authentication hook for the nnrpd login tests."""

import nnrpd


class Auth:
    def authenticate(self, attrs):
        if attrs["user"] == b"reader" and attrs["pass"] == b"test-password":
            return (281, "ok")
        return (481, "denied")


nnrpd.set_auth_hook(Auth())
