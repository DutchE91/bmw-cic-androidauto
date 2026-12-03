"""Host test. Run python tools/test_codingauto.py with GCC available."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
HARNESS = r'''
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#ifdef _WIN32
#include <io.h>
#define fsync _commit
#define open(path, flags, ...) _open(path, (flags) | _O_BINARY, ##__VA_ARGS__)
#endif
static FILE *reply(const char *cmd, const char *mode) {
    static int calls;
    (void)cmd; (void)mode;
    return fopen(calls++ ? "second" : "first", "rb");
}
#define TEST_CODING
#undef popen
#undef pclose
#define popen reply
#define pclose fclose
#define main helper_main
#include "codingauto.c"
#undef main
int main(void) {
    return access("unknown", 0) == 0 ? helper_main() : activate();
}
'''

OFF = 'codingtool set  gHMI fREMOTE_HMI vNICHT_AKTIV # 0x0 \n'
ON = 'codingtool set  gHMI fREMOTE_HMI vAKTIV # 0x1 \n'
RESTRICTED = 'codingtool set  gHMI fREMOTE_HMI vRESTRICTED # 0x2 \n'


def test():
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp)
        (path / 'test.c').write_text(HARNESS)
        exe = path / 'test.exe'
        subprocess.run(['gcc', '-Wall', '-Werror', '-I', str(ROOT / 'installer'),
                        'test.c', '-o', str(exe)], cwd=path, check=True)
        original = bytearray(range(120))
        original[19] = 0xc7
        active = original.copy()
        active[19] = 0xcf
        hmi = path / 'HMI'

        def check(data, first, second, rc, message, expected):
            hmi.write_bytes(data)
            (path / 'first').write_bytes(first.encode())
            (path / 'second').write_bytes(second.encode())
            result = subprocess.run([str(exe)], cwd=path, capture_output=True, text=True)
            assert result.returncode == rc and message in result.stdout, result
            assert hmi.read_bytes() == expected
            print(message)

        (path / 'unknown').touch()
        check(original, OFF, ON, 0, 'SKIP_UNKNOWN_TOOL', original)
        (path / 'unknown').unlink()
        check(original, OFF, ON, 20, 'BACKUP_FAILED', original)
        dump = path / 'AADUMP'
        dump.mkdir()
        check(original, RESTRICTED, ON, 0, 'SKIP_RESTRICTED', original)
        for data, response in [(original[:-1], OFF), (original + b'x', OFF),
                               (active, OFF), (original, OFF + ON), (original, 'bad')]:
            check(data, response, ON, 0, 'SKIP_UNKNOWN_STATE', data)
        assert not list(dump.iterdir())
        check(original, OFF, ON, 10, 'ACTIVATED_VERIFIED', active)
        backup, = dump.glob('HMI-*.bin')
        assert backup.read_bytes() == original
        check(active, ON, ON, 0, 'ALREADY_ACTIVE', active)
        check(original, OFF, OFF, 20, 'RESTORED', original)
        backup.write_bytes(b'other')
        check(original, OFF, ON, 20, 'BACKUP_FAILED', original)
        assert backup.read_bytes() == b'other'


if __name__ == '__main__':
    test()
