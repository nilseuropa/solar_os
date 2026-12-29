from pathlib import Path
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]


def test_backward_graphemes_agree_with_forward_boundaries():
    with tempfile.TemporaryDirectory() as temporary:
        source = Path(temporary, "grapheme.c")
        source.write_text(r'''
#include <assert.h>
#include <string.h>

#include "solar_os_utf8.h"

static void check(const char *text, size_t length)
{
    for (size_t offset = 0; offset <= length; offset++) {
        size_t expected = 0;
        for (size_t next = 0; next < offset;) {
            expected = next;
            next = solar_os_utf8_grapheme_next(text, offset, next);
        }
        assert(solar_os_utf8_grapheme_previous(text, offset) == expected);

        for (size_t split = 0; split <= length; split++) {
            expected = 0;
            for (size_t next = 0; next < offset;) {
                expected = next;
                next = solar_os_utf8_grapheme_next_split(text, split,
                    text + split, length - split, next);
            }
            assert(solar_os_utf8_grapheme_previous_split(text, split,
                text + split, length - split, offset) == expected);
        }
    }
}

int main(void)
{
    const char *samples[] = {
        "aa界東京\r\n漢字\ncafé", "a\xCC\x81" "b\xCC\xA7",
        "🇩🇪🇫🇷🇵🇱🇦", "👩‍👩‍👧‍👦🐈‍⬛", "क्‍षक्ष", "각각각",
        "\xD8\x80" "a\xCC\x81\r\n" "\x80\xC3" "b\xF0\x9F",
    };
    for (size_t i = 0; i < sizeof(samples) / sizeof(samples[0]); i++)
        check(samples[i], strlen(samples[i]));
    return 0;
}
''', encoding="utf-8")
        binary = Path(temporary, "grapheme")
        subprocess.run([
            "cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
            "-I", str(ROOT / "src/services"), "-I", str(ROOT / "include"),
            str(ROOT / "src/services/solar_os_utf8.c"), str(source), "-o", str(binary),
        ], check=True)
        subprocess.run([binary], check=True)
