"""Prepare an isolated Arduino sketch with its board and language specific dashboard."""
import argparse
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--destination', type=Path, required=True)
    parser.add_argument('--output-root', type=Path, required=True)
    parser.add_argument('--nano16', action='store_true')
    parser.add_argument('--english', action='store_true')
    args = parser.parse_args()
    project = args.project.resolve()
    chinese = project / 'zh-CN/dashboard_source.zh-CN.html'
    if not chinese.is_file():
        raise SystemExit(f'Missing Chinese dashboard: {chinese}')
    sketches = list(project.glob('*.ino'))
    if len(sketches) != 1:
        raise SystemExit('Expected exactly one root .ino file')
    excluded = {args.output_root.resolve(), (project / 'Final-Build').resolve()}

    def ignore(directory, names):
        return [name for name in names if name in {
            '.git', 'build', 'build_variants', 'Final-Build', '__pycache__', '.pio'
        } or (Path(directory) / name).resolve() in excluded]

    args.destination.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix='en-' if args.english else 'zh-CN-', dir=args.destination.resolve()))
    sketch = work / sketches[0].stem
    shutil.copytree(project, sketch, ignore=ignore)
    dashboard = sketch / 'dashboard_source.html'
    if not args.english:
        shutil.copyfile(chinese, dashboard)
    if args.nano16:
        # Match the backend's reserved CH343/UART0 pins in both embedded languages.
        data = dashboard.read_bytes()
        old = b'const canGpioInUse=[6,14,15,16,17,18,19,24,25,54];'
        if data.count(old) != 1:
            raise SystemExit('Check dashboard CAN GPIO exclusions before building NANO')
        data = data.replace(old, old.replace(b'25,54', b'25,37,38,54'))
        anchor = b'<button class="btn linkbtn" id="diagCanErrorsJson">'
        if data.count(anchor) != 1:
            raise SystemExit('Check dashboard diagnostic controls before building NANO')
        label = 'Reboot diagnostics JSON' if args.english else '重启诊断 JSON'
        button = ('<button class="btn linkbtn" id="diagReboots" '
                  'onclick="downloadFile(\'/api/system/reboot-diagnostics.json\','
                  f'\'P4-reboot-diagnostics.json\',\'{label}\')">{label}</button>')
        data = data.replace(anchor, button.encode() + anchor)
        dashboard.write_bytes(data.replace(b'placeholder="P4-CAN-XXXX"', b'placeholder="P4-3CAN-TESLA"'))
    subprocess.run([sys.executable, str(sketch / 'tools/build_dashboard.py')],
                   check=True, stdout=subprocess.DEVNULL)
    print(sketch)


if __name__ == '__main__':
    main()
