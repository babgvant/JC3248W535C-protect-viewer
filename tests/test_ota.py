"""Run the real OTA upload handler against host SDK mocks and check flash safety."""
import csv
import ast
import os
import re
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class OTATests(unittest.TestCase):
    def test_embedded_web_upload_flow(self):
        node = shutil.which('node')
        if not node:
            self.skipTest('Node.js is required for embedded web upload checks')
        source = (ROOT / 'firmware/main/web.c').read_text()
        page = source.split('static const char PAGE[]=')[1].split('\nstatic esp_err_t h_root')[0]
        html = ''.join(ast.literal_eval(s) for s in re.findall(r'"(?:[^"\\]|\\.)*"', page))
        script = html.split('<script>')[1].split('</script>')[0]
        with tempfile.TemporaryDirectory() as directory:
            js = Path(directory) / 'page.js'
            js.write_text(script)
            subprocess.run([node, '--check', str(js)], check=True, capture_output=True)
            result = subprocess.run([node, str(ROOT / 'tests/test_ota_web.cjs'), str(js)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_partition_layout_preserves_settings_and_factory(self):
        rows = list(csv.reader(line for line in (ROOT / 'firmware/partitions.csv').read_text().splitlines()
                               if line.strip() and not line.startswith('#')))
        partitions = {r[0].strip(): (r[1].strip(), r[2].strip(), int(r[3], 0), int(r[4], 0)) for r in rows}
        self.assertEqual(partitions['nvs'], ('data', 'nvs', 0x9000, 0x6000))
        self.assertEqual(partitions['phy_init'], ('data', 'phy', 0xf000, 0x1000))
        self.assertEqual(partitions['factory'], ('app', 'factory', 0x10000, 0x600000))
        self.assertEqual(partitions['otadata'][:2], ('data', 'ota'))
        self.assertEqual(partitions['otadata'][3], 8192)
        end = 0x9000
        for kind, subtype, offset, size in sorted(partitions.values(), key=lambda p: p[2]):
            self.assertGreaterEqual(offset, end)
            self.assertEqual(offset % (0x10000 if kind == 'app' else 0x1000), 0)
            end = offset + size
        self.assertLessEqual(end, 16 * 1024 * 1024)
        self.assertEqual(partitions['ota_0'][3], partitions['ota_1'][3])
        image = ROOT / 'firmware/build/protect_viewer.bin'
        if image.exists():
            self.assertLessEqual(image.stat().st_size, partitions['ota_0'][3])

    def test_ota_upload_failure_and_success_paths(self):
        compiler = shutil.which('cc') or shutil.which('clang') or shutil.which('gcc')
        vcvars = None
        if os.name == 'nt':
            compiler = shutil.which('cl')
            vswhere = Path(os.environ.get('ProgramFiles(x86)', 'C:/Program Files (x86)')) / 'Microsoft Visual Studio/Installer/vswhere.exe'
            if not compiler and vswhere.exists():
                install = subprocess.check_output([str(vswhere), '-latest', '-products', '*', '-property', 'installationPath'], text=True).strip()
                candidate = Path(install) / 'VC/Auxiliary/Build/vcvars64.bat'
                if candidate.is_file():
                    vcvars = candidate
        if not compiler and not vcvars:
            self.skipTest('A host C compiler is required for OTA handler tests')
        with tempfile.TemporaryDirectory() as directory:
            temp = Path(directory)
            for name in ('esp_http_server.h', 'esp_app_desc.h', 'esp_app_format.h', 'esp_log.h',
                         'esp_ota_ops.h', 'esp_system.h', 'esp_timer.h', 'cJSON.h',
                         'freertos/FreeRTOS.h', 'freertos/task.h'):
                header = temp / name
                header.parent.mkdir(parents=True, exist_ok=True)
                header.write_text('#include "ota_mock.h"\n')
            exe = temp / ('test_ota.exe' if os.name == 'nt' else 'test_ota')
            if os.name == 'nt':
                args = [compiler or 'cl', '/nologo', '/W3', '/D_CRT_SECURE_NO_WARNINGS',
                        '/I' + str(temp), '/I' + str(ROOT / 'tests'),
                        str(ROOT / 'tests/test_ota.c'), '/Fe:' + str(exe)]
                if vcvars:
                    batch = temp / 'compile.cmd'
                    batch.write_text('@echo off\ncall "' + str(vcvars) + '" >nul\n' + subprocess.list2cmdline(args) + '\n')
                    command = ['cmd.exe', '/d', '/c', str(batch)]
                else:
                    command = args
            else:
                command = [compiler, '-std=c11', '-I' + str(temp), '-I' + str(ROOT / 'tests'),
                           str(ROOT / 'tests/test_ota.c'), '-o', str(exe)]
            result = subprocess.run(command, cwd=temp, capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            result = subprocess.run([str(exe)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn('22 scenarios passed', result.stdout)


if __name__ == '__main__':
    unittest.main()
