"""Store the numeric PIN verifier in the project folder."""

import json
from dataclasses import dataclass
from hashlib import pbkdf2_hmac
from hmac import compare_digest
from pathlib import Path
from secrets import token_bytes
from tempfile import NamedTemporaryFile

PIN_PATH = Path(__file__).resolve().with_name("pin_settings.json")
ITERATIONS = 600_000


def valid_pin(pin: str) -> bool:
    return 4 <= len(pin) <= 8 and pin.isascii() and pin.isdecimal()


def derive(pin: str, salt: bytes) -> bytes:
    return pbkdf2_hmac("sha256", pin.encode("ascii"), salt, ITERATIONS)


@dataclass(frozen=True)
class PinVerifier:
    length: int
    salt: bytes
    digest: bytes

    def matches(self, pin: str) -> bool:
        return len(pin) == self.length and valid_pin(pin) and compare_digest(derive(pin, self.salt), self.digest)


def load_pin() -> PinVerifier | None:
    try:
        data = json.loads(PIN_PATH.read_text(encoding="utf-8"))
    except FileNotFoundError:
        return None
    try:
        version, length = data["version"], data["length"]
        salt, digest = bytes.fromhex(data["salt"]), bytes.fromhex(data["digest"])
    except (KeyError, TypeError) as error:
        raise ValueError("Invalid PIN settings") from error
    if version != 1 or type(length) is not int or not 4 <= length <= 8 or len(salt) != 16 or len(digest) != 32:
        raise ValueError("Invalid PIN settings")
    return PinVerifier(length, salt, digest)


def save_pin(pin: str) -> PinVerifier:
    if not valid_pin(pin):
        raise ValueError("PIN must be 4 to 8 ASCII digits")
    salt = token_bytes(16)
    verifier = PinVerifier(len(pin), salt, derive(pin, salt))
    data = {"version": 1, "length": verifier.length, "salt": salt.hex(), "digest": verifier.digest.hex()}
    temporary = None
    try:
        with NamedTemporaryFile(mode="w", encoding="utf-8", dir=PIN_PATH.parent,
                                prefix=".pin-settings-", suffix=".tmp", delete=False) as stream:
            temporary = Path(stream.name)
            json.dump(data, stream)
        temporary.replace(PIN_PATH)
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)
    return verifier
