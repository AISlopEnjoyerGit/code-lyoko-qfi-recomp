"""Makes the release: everything compiled except the game's own code, and what a player's PC needs to
translate and compile that from their own disc (see setup/).

    python packaging/package.py --version 1.0.0 --out ../dist [--sevenzip-level 9]

Run it after a normal build (build.py): it reads the compile and link commands of that build.
Nothing translated from the game nor any file of the disc goes in; check() makes sure of it.
"""
import argparse
import hashlib
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
BUILD = ROOT / 'build-windows'
TOOLS = ROOT.parent / 'tools'


def run(*command, cwd=BUILD):
    done = subprocess.run([str(c) for c in command], cwd=cwd, capture_output=True, text=True, encoding='utf8', errors='replace')
    if done.returncode:
        sys.exit(f'{command[0]}: {done.returncode}\n{done.stdout[-3000:]}\n{done.stderr[-3000:]}')
    return done.stdout.replace('\r', '')


def copy(source, target):
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, target)


def main():
    options = argparse.ArgumentParser()
    options.add_argument('--version', required=True)
    options.add_argument('--out', default=str(ROOT.parent / 'dist'))
    options.add_argument('--ninja', default=str(TOOLS / 'pyenv/Scripts/ninja.exe'))
    options.add_argument('--dotnet', default=str(TOOLS / 'dotnet/dotnet.exe'))
    options.add_argument('--nodtool', default=str(TOOLS / 'nodtool.exe'))
    options.add_argument('--upscaler', default=str(TOOLS / 'upscale/re'))
    options.add_argument('--repo', required=True, help='owner/name on GitHub, for the texts of the release')
    options.add_argument('--no-zip', action='store_true')
    options = options.parse_args()

    name = f'CodeLyokoQFI-v{options.version}-win-x64'
    out = pathlib.Path(options.out).resolve()
    top = out / name
    if top.exists():
        shutil.rmtree(top)
    kit, game = top / 'kit', top / 'Game'

    cache = (BUILD / 'CMakeCache.txt').read_text('utf8')
    compiler = pathlib.Path(re.search(r'^CMAKE_CXX_COMPILER:\w+=(.+)$', cache, re.M).group(1))
    if not (compiler.parent / "ld.lld.exe").exists() or not compiler.is_absolute():
        compiler = pathlib.Path(shutil.which(compiler.name))
    compiler = compiler.resolve()
    toolchain = compiler.parent.parent

    # --- how each group of generated files is compiled
    commands = run(options.ninja, '-t', 'commands', 'WiiCompiled.exe').split('\n')

    def words(line):
        return [w.replace('\\"', '"') for w in re.findall(r'(?:[^\s"\\]|\\.|\\|"[^"]*")+', line)]

    def flags(needle):
        line = next(c for c in commands if needle in c and ' -c ' in c)
        kept, skip = [], 0
        parts = words(line)[1:]
        for i, w in enumerate(parts):
            if skip:
                skip -= 1
            elif w in ('-MT', '-MF', '-o', '-c'):
                skip = 1
            elif w == '-Xclang':
                skip = 1  # the precompiled header, which setup names itself
            elif w in ('-isystem',):
                skip = 1
            elif w in ('-MD', '-Winvalid-pch', '-pipe') or w.startswith(('-ffile-prefix-map', '-I')):
                pass
            else:
                kept.append(w)
        return kept

    includes = ['-I{kit}/port/runtime/include', '-I{kit}/port/runtime/src', '-I{work}', '-I{kit}/port/aurora-main/include']
    shard = flags('build_shards/base_dispatch/') + includes
    data = flags('generated/data_sections_init.cpp') + includes

    # --- the headers those use, and no others
    closure = set()
    text = run(options.ninja, '-t', 'deps')
    for block in text.split('\n\n'):
        head, *files = [line.strip() for line in block.strip().split('\n')]
        if any(part in head for part in ('mkw_base_shared.dir', 'mkw_base_registration.dir', 'mkw_game_data.dir')):
            closure.update((BUILD / f).resolve() for f in files)
    for f in sorted(closure):
        if f.is_relative_to(toolchain):
            copy(f, kit / 'toolchain' / f.relative_to(toolchain))
        elif f.is_relative_to(ROOT / 'runtime/include') or f.is_relative_to(ROOT / 'aurora-main/include'):
            copy(f, kit / 'port' / f.relative_to(ROOT))
        elif not (f.is_relative_to(ROOT / 'generated') or f.is_relative_to(BUILD) or f.is_relative_to(ROOT / 'runtime/game')):
            sys.exit(f'unexpected header {f}')

    # --- the compiler
    programs = {'clang++.exe', 'ld.lld.exe'}
    programs.update(p.name for p in (toolchain / 'bin').glob('clang-[0-9]*.exe'))
    programs.update(p.name for p in (toolchain / 'bin').glob('*.cfg'))
    todo = list(programs)
    while todo:
        binary = toolchain / 'bin' / todo.pop()
        for dll in re.findall(rb'[\w+.-]+\.dll', binary.read_bytes()) if binary.suffix != '.cfg' else []:
            dll = dll.decode()
            if dll not in programs and (toolchain / 'bin' / dll).exists() and not dll.startswith(('libclang_rt', 'liblldb', 'libpython', 'libomp')):
                programs.add(dll)
                todo.append(dll)
    for p in sorted(programs):
        copy(toolchain / 'bin' / p, kit / 'toolchain/bin' / p)
    copy(toolchain / 'LICENSE.TXT', kit / 'toolchain/LICENSE.TXT')

    # --- what is linked
    ninja = (BUILD / 'build.ninja').read_text('utf8').replace('$\n', '').replace('$:', ':')
    link = ninja[ninja.index('\nbuild WiiCompiled.exe'):]
    link = link[:link.index('\n\n')]
    inputs = []
    for item in link.split('\n')[1].split(' | ')[0].split()[3:]:
        if 'mkw_base_registration.dir' in item or '/generated/' in item or 'data_sections_init_blobs' in item:
            continue  # made from the game
        target = 'lib/' + re.sub(r'[^\w.]+', '_', item.replace('CMakeFiles/', ''))
        copy(BUILD / item, kit / target)
        inputs.append('{kit}/' + target)
    inputs += ['{registration}']
    system = []
    for item in re.search(r'LINK_LIBRARIES = (.*)', link).group(1).split():
        if item.endswith('libmkw_base_shared.a'):
            inputs.append('{translated}')
        elif item.startswith('-l'):
            inputs.append(item)
            system.append(item[2:])
        else:
            target = 'lib/' + pathlib.PurePosixPath(item).name
            if not (kit / target).exists():
                copy(BUILD / item, kit / target)
            inputs.append('{kit}/' + target)
    # the driver adds its own
    with tempfile.TemporaryDirectory() as folder:
        empty = pathlib.Path(folder) / 'x.o'
        empty.touch()
        driver = subprocess.run([str(compiler), '-###', '-static', '-mwindows', str(empty), '-o', 'x.exe'], capture_output=True, text=True).stderr
    words_of_link = re.findall(r'"([^"]*)"', driver.strip().split('\n')[-1])
    if '-lmingw32' not in words_of_link:
        sys.exit('the link command of the compiler was not understood:\n' + driver)
    for word in words_of_link:
        if word.startswith('-l'):
            system.append(word[2:])
        elif word.endswith(('.o', '.a')) and pathlib.Path(word.replace('\\\\', '/')).name != 'x.o':
            f = pathlib.Path(word.replace('\\\\', '/')).resolve()
            copy(f, kit / 'toolchain' / f.relative_to(toolchain))
    libraries = toolchain / 'x86_64-w64-mingw32/lib'
    for lib in sorted(set(system)):
        found = [libraries / lib[1:]] if lib.startswith(':') else [libraries / f'lib{lib}{end}' for end in ('.a', '.dll.a')]
        if not any(f.exists() for f in found):
            sys.exit(f'-l{lib}: not in the toolchain')
        for f in found:
            if f.exists():
                copy(f, kit / 'toolchain' / f.relative_to(toolchain))

    # --- the translator reads the runtime's sources: which functions are written by hand
    for f in [*(ROOT / 'runtime/src').rglob('*'), *(ROOT / 'runtime/include').rglob('*')]:
        if f.is_file():
            copy(f, kit / 'port' / f.relative_to(ROOT))
    for f in (ROOT / 'projects/lyoko-rlkpfk').iterdir():
        copy(f, kit / 'port' / f.relative_to(ROOT))
    copy(options.nodtool, kit / 'nodtool.exe')

    dol = re.search(r'sha256:\s*([0-9a-f]{64})', (ROOT / 'projects/lyoko-rlkpfk/recomp.yml').read_text('utf8')).group(1)
    (kit / 'kit.json').write_text(json.dumps({
        'Version': options.version,
        'DolSha256': dol,
        'Precompiled': '{kit}/port/runtime/include/guest_abi/guest_abi_pch.h',
        'ShardFlags': shard,
        'RegistrationFlags': shard,
        'DataFlags': data,
        'LinkFlags': ['-O3', '-static', '-mwindows', '-s'],
        'LinkInputs': inputs,
    }, indent=1), 'utf8')

    # --- next to the game
    for f in ('webgpu_dawn.dll', 'dxcompiler.dll', 'dxil.dll'):
        copy(BUILD / '_deps/dawn_prebuilt-src/bin' / f, game / f)
    copy(ROOT / 'runtime/assets/default.toml', game / 'default.toml')
    copy(ROOT / 'runtime/assets/dsp/dsp_coef.bin', game / 'dsp_coef.bin')
    copy(ROOT / 'runtime/assets/pipeline/initial_pipeline_cache.db', game / 'initial_pipeline_cache.db')
    shutil.copytree(ROOT / 'runtime/assets/wii', game / 'wii_bootstrap')
    shutil.copytree(ROOT / 'runtime/assets/fonts', game / 'font')
    upscaler = pathlib.Path(options.upscaler)
    for f in ('realesrgan-ncnn-vulkan.exe', 'vcomp140.dll', 'models/realesr-animevideov3-x4.bin', 'models/realesr-animevideov3-x4.param'):
        copy(upscaler / f, game / 'upscale' / f)

    # --- the program that makes and starts it
    publish = out / 'exe'
    run(options.dotnet, 'publish', ROOT / 'setup/CodeLyoko.csproj', '-c', 'Release', '-o', publish, f'-p:LyokoVersion={options.version}',
        f'-p:LyokoIcon={ROOT / "runtime/resources/CodeLyoko.ico"}', '-v', 'q', cwd=ROOT)
    copy(publish / 'CodeLyoko.exe', top / 'CodeLyoko.exe')
    for f in ('LICENSE', 'THIRD-PARTY-NOTICES.md'):
        copy(ROOT / f, top / f)
    launcher = json.loads((ROOT / 'recomplauncher.json').read_text('utf8'))
    launcher = {'$schema': launcher.pop('$schema'), 'format': launcher.pop('format'), 'repo': options.repo, **launcher}
    (top / 'recomplauncher.json').write_text(json.dumps(launcher, indent=2, ensure_ascii=False) + '\n', 'utf8', newline='\n')
    text = (ROOT / 'packaging/README.txt').read_text('utf8').replace('@REPO@', options.repo)
    (top / 'README.txt').write_text(text, 'utf-8-sig', newline='\r\n')

    # --- license texts
    sources = {d.name.removesuffix('-src'): d for d in sorted((BUILD / '_deps').glob('*-src'))}
    sources.update({d.name: d for d in sorted((ROOT / 'runtime/third_party').iterdir()) if d.is_dir()})
    sources.update({'aurora': ROOT / 'aurora-main', 'streamline-headers': ROOT / 'third_party/streamline', 'fsr-headers': ROOT / 'third_party/fidelityfx', 'bc7enc': ROOT / 'third_party/bc7enc',
                    'rajdhani': ROOT / 'runtime/assets/fonts'})
    for component, folder in sources.items():
        for f in folder.iterdir():
            if f.is_file() and re.match(r'(licen[sc]e|copying|copyright|notice|ofl|3rd-party)', f.name, re.I):
                copy(f, top / 'licenses' / f'{component}-{f.name}')
    for f in (ROOT / 'packaging/licenses').iterdir():
        copy(f, top / 'licenses' / f.name)

    check(top)
    files = [f for f in top.rglob('*') if f.is_file()]
    print(f'{name}: {len(files)} files, {sum(f.stat().st_size for f in files) / 1e6:.0f} MB')
    if options.no_zip:
        return
    archive = out / f'{name}.zip'
    with zipfile.ZipFile(archive, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for f in sorted(files):
            z.write(f, f'{name}/{f.relative_to(top).as_posix()}')
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    (out / f'{name}.zip.sha256').write_text(f'{digest}  {archive.name}\n', 'utf8', newline='\n')
    print(f'{archive.name}: {archive.stat().st_size / 1e6:.0f} MB, sha256 {digest}')


def check(top):
    """No translated code, no piece of the game's program or disc, and nothing about the PC it was made on."""
    bad = []
    home = pathlib.Path.home().name.lower()
    # an ordinary word, as in a container or on GitHub's machines: the folder it was made in instead
    private = [str(ROOT.parent).lower() if home in ('root', 'runner') else home, *os.environ.get('LYOKO_PRIVATE_WORDS', '').lower().split()]
    dol = (ROOT / 'game-lyoko/sys/main.dol')
    pieces = []
    if dol.exists():
        program = dol.read_bytes()
        # the Wii Remote's encryption tables are in every open implementation of it, this runtime's too
        known = bytes(int(x, 16) for x in re.findall(r'0x([0-9a-fA-F]{2})\b', (ROOT / 'runtime/src/wiimote/wiimote_ext_crypto.cpp').read_text('utf8')))

        def tells(p):  # not runs of one thing nor counting tables (00F0 00F1 ..., ABCDEF), which any library has
            steps = [{(y - x) % 256 for x, y in zip(p[k::2], p[k + 2::2])} for k in (0, 1)]
            return len(set(p)) > 10 and min(map(len, steps)) > 3 and p not in known

        # a piece of 24 bytes every 1 KB
        pieces = [p for p in (program[i:i + 24] for i in range(0x100, len(program) - 24, 1024)) if tells(p)]
    for f in top.rglob('*'):
        if not f.is_file() or f.is_symlink():
            continue
        if f.suffix.lower() in ('.dol', '.tpl', '.thp', '.gcn', '.pc', '.wbfs', '.iso'):
            bad.append(f'{f}: a file of the disc')
        content = f.read_bytes()
        lower = content.lower()
        for word in private:
            if word.encode() in lower:
                bad.append(f'{f}: {word}')
        if b'void func_80' in content and 'runtime' not in f.parts:
            bad.append(f'{f}: translated code')
        hits = sum(p in content for p in pieces)
        if hits:
            bad.append(f'{f}: {hits} pieces of main.dol')
    if bad:
        sys.exit('NOT CLEAN\n' + '\n'.join(bad[:40]))
    print(f'clean: {len(pieces)} pieces of main.dol looked for, none found')


if __name__ == '__main__':
    main()
