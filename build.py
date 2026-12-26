#!/usr/bin/env python3
"""Builds the port for development, on Windows.

    python build.py --dol path/to/sys/main.dol          first time: translate, configure, compile
    python build.py                                     after changing the runtime
    python build.py --translate                         after changing the translator or projects/
    python packaging/package.py --help                  the release (see docs/building.md)

Needs in PATH: clang++ (llvm-mingw, UCRT, x86_64), cmake, ninja and dotnet (SDK 8). --tools names a folder
with cppwinrt/include (the Microsoft.Windows.CppWinRT package plus its generated headers).
"""
import argparse
import hashlib
import os
import pathlib
import re
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent
BUILD = ROOT / 'build-windows'
PROJECT = 'projects/lyoko-rlkpfk/recomp.yml'


def run(*command):
    print('>', ' '.join(str(c) for c in command[:6]), '...', flush=True)
    code = subprocess.run([str(c) for c in command], cwd=ROOT).returncode
    if code:
        sys.exit(code)


def translate():
    cli = ROOT / 'translator/src/Translator.Cli'
    run('dotnet', 'build', cli / 'Translator.Cli.csproj', '-c', 'Release', '-v', 'q', '--nologo')
    tool = ['dotnet', cli / 'bin/Release/net8.0/Translator.Cli.dll']
    run(*tool, 'translate-recursive', '0x8000403C', '--project', PROJECT, '--outdir', 'generated/functions',
        '--output-metadata', 'generated/base_translation_output.json', '--production-source-bundle',
        'generated/base_translation_sources.bin', '--no-function-files', '--prune-stale', '--threads', str(os.cpu_count()))
    run(*tool, 'generate-data-init', '--project', PROJECT)
    run(*tool, 'emit-build-shards', '--project', PROJECT, '--base-metadata', 'generated/base_translation_output.json',
        '--base-functions-dir', 'generated/functions', '--native-source-dir', 'runtime/src', '--out', 'generated/build_shards')


def configure(tools):
    # no path of this PC inside what is shipped
    flags = f'-ffile-prefix-map={ROOT.parent.as_posix()}/=/lyoko/ -ffile-prefix-map={tools.as_posix()}/=/tools/'
    run('cmake', '-S', 'runtime', '-B', BUILD, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_C_COMPILER=clang',
        '-DCMAKE_CXX_COMPILER=clang++', f'-DCMAKE_C_FLAGS={flags}', f'-DCMAKE_CXX_FLAGS={flags}', '-DCMAKE_EXE_LINKER_FLAGS=-static',
        f'-DMKW_AURORA_DIR={(ROOT / "aurora-main").as_posix()}', '-DMKW_BUILD_PRODUCTS=ON', '-DMKW_BUILD_PLATFORM_TESTS=OFF',
        '-DMKW_SETUP_VERSION=lyoko', '-DMKW_USE_PREBUILT_RUNTIME=OFF',
        f'-DMKW_TRANSLATED_SHARD_MANIFEST={(ROOT / "generated/build_shards/shards.cmake").as_posix()}',
        f'-DMKW_CPPWINRT_INCLUDE_DIR={(tools / "cppwinrt/include").as_posix()}', '-DBUILD_SHARED_LIBS=OFF', '-DAURORA_SDL3_PROVIDER=vendor',
        '-DAURORA_SDL3_LINKAGE=static', '-DSDL_INSTALL=OFF',
        f'-DAURORA_STREAMLINE_INCLUDE_DIR={(ROOT / "third_party/streamline/include").as_posix()}',
        f'-DAURORA_FSR_INCLUDE_DIR={(ROOT / "third_party/fidelityfx").as_posix()}')


def main():
    options = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    options.add_argument('--dol', type=pathlib.Path, help='main.dol of the European game (RLKPFK)')
    options.add_argument('--tools', type=pathlib.Path, default=ROOT.parent / 'tools')
    options.add_argument('--translate', action='store_true')
    options.add_argument('--configure', action='store_true')
    options = options.parse_args()
    for tool in ('clang++', 'cmake', 'ninja', 'dotnet'):
        if not shutil.which(tool):
            sys.exit(f'{tool} is not in PATH')

    dol = ROOT / 'game-lyoko/sys/main.dol'
    if options.dol:
        wanted = re.search(r'sha256:\s*([0-9a-f]{64})', (ROOT / PROJECT).read_text('utf8')).group(1)
        if hashlib.sha256(options.dol.read_bytes()).hexdigest() != wanted:
            sys.exit(f'{options.dol} is not the main.dol of RLKPFK')
        dol.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(options.dol, dol)
    if not dol.exists():
        sys.exit('The game has to come from your own disc: --dol path/to/sys/main.dol')

    if options.translate or not (ROOT / 'generated/build_shards/shards.cmake').exists():
        translate()
    if options.configure or not (BUILD / 'build.ninja').exists():
        configure(options.tools.resolve())
    run('cmake', '--build', BUILD, '--target', 'WiiCompiled')
    print('build-windows/WiiCompiled.exe')


if __name__ == '__main__':
    main()
