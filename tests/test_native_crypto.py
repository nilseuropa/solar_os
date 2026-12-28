"""Native crypto service primitives and the Ed25519 code they share with SC2."""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest
from host_cc import host_sanitizer_flags

ROOT = Path(__file__).resolve().parents[1]
SERVICES = ROOT / "src/services"
WG = ROOT / "components/wireguard_lwip/src"
P = 2**255 - 19
D = -121665 * pow(121666, -1, P) % P


def add(a, b):
    """Affine addition on -x^2 + y^2 = 1 + d x^2 y^2."""
    t = D * a[0] * b[0] * a[1] * b[1] % P
    return ((a[0] * b[1] + a[1] * b[0]) * pow(1 + t, -1, P) % P,
            (a[1] * b[1] + a[0] * b[0]) * pow(1 - t, -1, P) % P)


def field(limbs):
    """Value of ten signed limbs with alternating 26 and 25 bits."""
    return sum(limb << (51 * i + 1) // 2 for i, limb in enumerate(limbs)) % P


class NativeCryptoTest(unittest.TestCase):
    def test_published_vectors_and_arguments(self):
        with tempfile.TemporaryDirectory() as directory:
            flags = [*host_sanitizer_flags(), "-std=c11", "-g", "-O1"]
            objects = []
            for name in ("x25519", "chacha20", "poly1305-donna"):
                objects.append(str(Path(directory) / f"{name}.o"))
                subprocess.run(["cc", *flags, "-w", "-I" + str(WG), "-c",
                                str(WG / f"crypto/refc/{name}.c"), "-o", objects[-1]], check=True)
            binary = Path(directory) / "native_crypto"
            subprocess.run(["cc", *flags, "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                            "-fno-sanitize-recover=all", "-DSOLAR_OS_SDK_PSA_CRYPTO=1",
                            *("-I" + str(path) for path in (ROOT / "tests/host/native_crypto_stubs", ROOT / "tests/host",
                                                            WG, ROOT / "include", ROOT / "src", SERVICES)),
                            str(ROOT / "tests/host/native_crypto_test.c"),
                            str(SERVICES / "solar_os_native_crypto_primitives.c"), str(SERVICES / "solar_os_ed25519.c"),
                            *objects, "-lcrypto", "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True, timeout=60)

    def test_ed25519_constants_and_base_table(self):
        text = (SERVICES / "solar_os_ed25519_tables.h").read_text(encoding="utf-8")
        text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)

        def numbers(name):
            body = re.search(re.escape(name) + r"(?:\[\d+\])+ = \{(.*?)\};", text, re.S).group(1)
            return [int(value, 0) for value in re.findall(r"-?(?:0x[0-9a-fA-F]+|\d+)", body)]

        self.assertEqual(field(numbers("ED25519_D")), D)
        self.assertEqual(field(numbers("ED25519_D2")), 2 * D % P)
        self.assertEqual(pow(field(numbers("ED25519_SQRTM1")), 2, P), P - 1)
        order = sum(word << 32 * i for i, word in enumerate(numbers("ED25519_L")))
        self.assertEqual(order, 2**252 + 27742317777372353535851937790883648493)

        table = numbers("ED25519_BASE")
        self.assertEqual(len(table), 8 * 8 * 30)
        base = (15112221349535400772501151409588531511454012693041857206046113283949847762202, 4 * pow(5, -1, P) % P)
        for i in range(8):
            point = base
            for j in range(8):
                entry = table[(8 * i + j) * 30:][:30]
                x, y = point
                self.assertEqual([field(entry[k:k + 10]) for k in (0, 10, 20)],
                                 [(y + x) % P, (y - x) % P, 2 * D * x * y % P], (i, j))
                self.assertTrue(all(abs(limb) <= 2**(25 - k % 2) + 1 for k, limb in enumerate(entry)))
                point = add(point, base)
            for _ in range(32):
                base = add(base, base)


if __name__ == "__main__":
    unittest.main()
