"""Exercise the check-only build entry point without touching a serial port."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


PROJECT = Path(__file__).resolve().parents[1]


class FlashCapacityCheck(unittest.TestCase):
    def test_probe_results(self):
        cases = [
            ("Detected flash size: 16MB", 0, False, "detected 16 MB, build requires 32 MB"),
            ("Detected flash size: 32 MB", 0, True, "Flash capacity check passed"),
            ("Detected flash size: 64MB", 0, True, "Flash capacity check passed"),
            ("Detected flash size: Unknown", 0, False, "single flash capacity"),
            ("Detected flash size: 16MB\nDetected flash size: 32MB", 0, False, "single flash capacity"),
            ("Detected flash size: 32MB", 2, False, "esptool exit 2"),
        ]
        cases = [(result, code, ok, message, []) for result, code, ok, message in cases]
        cases.extend([
            ("Detected flash size: 16MB", 0, True, "16 MB required", ["-NanoListen"]),
            ("Detected flash size: 8MB", 0, False, "detected 8 MB, build requires 16 MB", ["-NanoListen"]),
        ])
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            script = root / "Compile-P4-Variants.ps1"
            shutil.copyfile(PROJECT / script.name, script)
            config = Path("firmware/nano-listen/sdkconfig.defaults")
            (root / config.parent).mkdir(parents=True)
            shutil.copyfile(PROJECT / config, root / config)
            (root / "esptool.py").write_text(
                "import os, sys\n"
                "assert sys.argv[1:] == ['--chip', 'esp32p4', '--port', 'COM42', '--no-stub', 'flash_id']\n"
                "print(os.environ['PROBE_OUTPUT'])\n"
                "sys.exit(int(os.environ['PROBE_EXIT']))\n",
                encoding="utf-8",
            )
            for output, status, passed, expected, args in cases:
                with self.subTest(output=output, status=status, args=args):
                    env = dict(os.environ, PYTHONPATH=folder, PROBE_OUTPUT=output, PROBE_EXIT=str(status))
                    run = subprocess.run(
                        ["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass",
                         "-File", str(script), "-CheckFlashPort", "COM42", *args],
                        cwd=root, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                        text=True, errors="replace", timeout=20,
                    )
                    self.assertEqual(run.returncode == 0, passed, run.stdout)
                    self.assertIn(expected, " ".join(run.stdout.split()))
                    self.assertFalse((root / "build_variants").exists())
                    self.assertFalse((root / "Final-Build").exists())


if __name__ == "__main__":
    unittest.main()
