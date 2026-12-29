#!/usr/bin/env python3
import argparse
import importlib.util
import json
import re
import shutil
import subprocess
import sys
import tarfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
RESOURCES = ['profiles', 'nonplanar', 'info', 'printers', 'filament_mixing', 'fonts', 'handy_models', 'calib', 'cert', 'flush']
GLIBC = re.compile(r'(lib(c|m|pthread|dl|rt)\.so|ld-linux)')

spec = importlib.util.spec_from_file_location('stage', ROOT / 'desktop/scripts/stage-ci.py')
stage = importlib.util.module_from_spec(spec)
spec.loader.exec_module(stage)


def linux_libraries(tool, engine):
    libraries = engine / 'lib'
    libraries.mkdir()
    linked = subprocess.check_output(['ldd', str(tool)], text=True)
    for source in map(Path, re.findall(r'=> (/\S+)', linked)):
        if not GLIBC.match(source.name):
            shutil.copy(source, libraries / source.name)
    for library in libraries.iterdir():
        stage.run('patchelf', '--set-rpath', '$ORIGIN', library)
    stage.run('strip', '--strip-unneeded', tool)
    stage.run('patchelf', '--set-rpath', '$ORIGIN/lib', tool)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--os', choices=['linux', 'mac', 'win'], required=True)
    parser.add_argument('--arch', choices=['x64', 'arm64'], required=True)
    parser.add_argument('--tool', type=Path, required=True)
    parser.add_argument('--version', required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()

    name = f'PancakeSlicer-{args.version}-{args.os}-{args.arch}'
    top = args.output.resolve() / name
    engine = top / 'resources/engine'
    resources = engine / 'resources'
    engine.mkdir(parents=True)
    tool = engine / args.tool.name
    shutil.copy2(args.tool, tool)
    tool.chmod(0o755)
    prefix = ROOT / 'engine/deps/build/OrcaSlicer_dep/usr/local'
    if args.os == 'mac':
        stage.mac_libraries(tool, prefix, engine)
    elif args.os == 'win':
        stage.windows_libraries(tool, prefix, engine)
    else:
        linux_libraries(tool, engine)

    for folder in RESOURCES:
        shutil.copytree(ROOT / 'engine/resources' / folder, resources / folder)
    stage.run(tool, '--flatten-catalog', resources / 'catalog', '--profiles', ROOT / 'engine/resources/profiles')
    stage.run(sys.executable, ROOT / 'desktop/scripts/compact-profiles.py', resources, stdout=subprocess.DEVNULL)
    shutil.copy2(ROOT / 'LICENSE', top / 'LICENSE')
    stage.payload_modes(top, {tool})

    test = args.output.resolve() / 'test.gcode'
    stage.run(tool, '--profiles', resources / 'profiles', '--printer', 'Voron 2.4 350 0.4 nozzle', '--process', '0.20mm Standard',
              '--filament', 'Generic PLA', '--force-planar', '-o', test, resources / 'handy_models/Voron_Design_Cube_v7.drc',
              stdout=subprocess.DEVNULL)
    lines = test.read_bytes().count(b'\nG1 ')
    if lines < 1000:
        raise RuntimeError(f'The packaged engine wrote only {lines} moves')
    test.unlink()

    files = sorted(path for path in top.rglob('*') if path.is_file())
    if args.os == 'linux':
        archive = top.with_name(name + '.tar.gz')
        with tarfile.open(archive, 'w:gz', compresslevel=6) as out:
            for path in files:
                out.add(path, path.relative_to(top.parent))
    else:
        archive = top.with_name(name + '.zip')
        with zipfile.ZipFile(archive, 'w', zipfile.ZIP_DEFLATED, compresslevel=6) as out:
            for path in files:
                out.write(path, path.relative_to(top if args.os == 'win' else top.parent))
    print(json.dumps({'archive': archive.name, 'bytes': archive.stat().st_size, 'files': len(files), 'moves': lines}))


if __name__ == '__main__':
    main()
