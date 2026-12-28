"""Constants of the Ed25519 code, recomputed from the curve definition."""
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[1]
SERVICES = ROOT / "src/services"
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
