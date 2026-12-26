"""The release for Linux (an AppImage) and for macOS (Code Lyoko.app in a zip). Like package.py, which is the one for Windows:
everything compiled except the game's own code, and what is needed to translate and compile that from the player's disc.

    python3 packaging/package_unix.py --version 1.0.0 --repo owner/name --build build-linux --out ../dist

Run it on the system it is for, after a build of WiiCompiled. Linux takes its compiler along; macOS uses Apple's command line
tools, which may not be passed on.
"""
import argparse
import hashlib
import json
import os
import pathlib
import platform
import plistlib
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import urllib.request
import zipfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import package  # check() and copy()

ROOT = pathlib.Path(__file__).resolve().parent.parent
MAC = sys.platform == 'darwin'
ARCH = platform.machine()  # x86_64 or arm64
NOD = 'https://github.com/encounter/nod/releases/download/v2.0.0-alpha.12/'
UPSCALER = 'https://github.com/xinntao/Real-ESRGAN/releases/download/v0.2.5.0/realesrgan-ncnn-vulkan-20220424-'
RUNTIME = 'https://github.com/AppImage/type2-runtime/releases/download/continuous/runtime-x86_64'
GLIBC = ('libc.so', 'libm.so', 'libdl.so', 'libpthread.so', 'librt.so', 'ld-linux', 'linux-vdso', 'libresolv.so')


def run(*command, cwd=ROOT, env=None):
    done = subprocess.run([str(c) for c in command], cwd=cwd, capture_output=True, text=True, errors='replace', env=env)
    if done.returncode:
        sys.exit(f'{command[0]}: {done.returncode}\n{done.stdout[-3000:]}\n{done.stderr[-3000:]}')
    return done.stdout


def copy(source, target):
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy(pathlib.Path(source).resolve(), target)  # with its permissions


def fetch(address, cache):
    target = cache / address.rsplit('/', 1)[1]
    if not target.exists():
        cache.mkdir(parents=True, exist_ok=True)
        with urllib.request.urlopen(address) as answer:
            data = answer.read()
        target.write_bytes(data)
    return target


def libraries_of(binary):
    """The shared libraries a program brings along, without glibc's."""
    found = {}
    for line in run('ldd', binary).split('\n'):
        match = re.match(r'\s*(\S+) => (/\S+)', line)
        if match and not match.group(1).startswith(GLIBC):
            found[match.group(1)] = pathlib.Path(match.group(2))
    return found


def main():
    options = argparse.ArgumentParser()
    options.add_argument('--version', required=True)
    options.add_argument('--repo', required=True)
    options.add_argument('--build', required=True)
    options.add_argument('--out', default=str(ROOT.parent / 'dist'))
    options.add_argument('--dotnet', default='dotnet')
    options.add_argument('--no-archive', action='store_true')
    options = options.parse_args()
    build = pathlib.Path(options.build).resolve()
    out = pathlib.Path(options.out).resolve()
    cache = out / 'downloads'
    system = f'macos-{ARCH}' if MAC else 'linux-x86_64'
    name = f'CodeLyokoQFI-v{options.version}-{system}'
    top = out / name
    shutil.rmtree(top, ignore_errors=True)
    if MAC:
        app = top / 'Code Lyoko.app/Contents'
        binaries, files = app / 'MacOS', app / 'Resources'
    else:
        app = top
        binaries = files = top / 'usr/bin'
    kit, game = files / 'kit', files / 'Game'

    cmake = (build / 'CMakeCache.txt').read_text('utf8')
    compiler = pathlib.Path(shutil.which(re.search(r'^CMAKE_CXX_COMPILER:\w+=(.+)$', cmake, re.M).group(1)))

    # --- how each group of generated files is compiled
    commands = run('ninja', '-t', 'commands', 'WiiCompiled', cwd=build).split('\n')

    def flags(needle):
        line = next(c for c in commands if needle in c and ' -c ' in c)
        parts = [w.replace('\\"', '"') for w in re.findall(r'(?:[^\s"\\]|\\.|"[^"]*")+', line)][1:]
        kept, skip = [], 0
        for w in parts:
            if skip:
                skip -= 1
            elif w in ('-MT', '-MF', '-o', '-c', '-Xclang', '-isystem', '-isysroot'):  # -Xclang: the precompiled header, which setup names itself
                skip = 1
            elif w not in ('-MD', '-Winvalid-pch', '-pipe') and not w.startswith(('-ffile-prefix-map', '-I', '-fpch', '-isysroot')):
                kept.append(w)
        return kept

    sysroot = [] if MAC else ['--sysroot={kit}/toolchain/sysroot']
    includes = ['-I{kit}/port/runtime/include', '-I{kit}/port/runtime/src', '-I{work}', '-I{kit}/port/aurora-main/include']
    shard = flags('build_shards/base_dispatch/') + sysroot + includes
    data = flags('generated/data_sections_init.cpp') + sysroot + includes
    blobs = [*sysroot, *(['-arch', ARCH] if MAC else [])]
    if MAC and '-arch' not in shard:
        shard, data = ['-arch', ARCH, *shard], ['-arch', ARCH, *data]

    # --- the headers those use, and no others
    toolchain = kit / 'toolchain'
    llvm = compiler.resolve().parent.parent
    closure = set()
    for block in run('ninja', '-t', 'deps', cwd=build).split('\n\n'):
        head, *names = [line.strip() for line in block.strip().split('\n')]
        if any(part in head for part in ('mkw_base_shared.dir', 'mkw_base_registration.dir', 'mkw_game_data.dir')):
            closure.update(pathlib.Path(os.path.normpath(build / f)) for f in names)
    for f in sorted(closure):
        if f.is_relative_to(ROOT):
            if f.is_relative_to(ROOT / 'runtime/include') or f.is_relative_to(ROOT / 'aurora-main/include'):
                copy(f, kit / 'port' / f.relative_to(ROOT))
            elif not (f.is_relative_to(ROOT / 'generated') or f.is_relative_to(build) or f.is_relative_to(ROOT / 'runtime/game')):
                sys.exit(f'unexpected header {f}')
        elif MAC:
            pass  # Apple's, which come with its tools
        elif f.is_relative_to(llvm):
            copy(f, toolchain / f.relative_to(llvm))
        else:
            copy(f, toolchain / 'sysroot' / f.relative_to('/'))

    # --- what is linked
    ninja = (build / 'build.ninja').read_text('utf8').replace('$\n', '').replace('$:', ':')
    link = ninja[ninja.index('\nbuild WiiCompiled:'):]
    link = link[:link.index('\n\n')]
    inputs = []
    for item in link.split('\n')[1].split(' | ')[0].split()[3:]:
        if 'mkw_base_registration.dir' in item or '/generated/' in item:
            continue  # made from the game
        target = 'lib/' + re.sub(r'[^\w.]+', '_', item.replace('CMakeFiles/', ''))
        copy(build / item, kit / target)
        inputs.append('{kit}/' + target)
    inputs.append('{registration}')
    if not MAC:
        copy(build / 'glibc_compat.o', kit / 'lib/glibc_compat.o')
        inputs.append('{kit}/lib/glibc_compat.o')
    parts = re.search(r'LINK_LIBRARIES = (.*)', link).group(1).split()
    while parts:
        item = parts.pop(0)
        if item.endswith('libmkw_base_shared.a'):
            inputs.append('{translated}')
        elif item in ('-framework', '-weak_framework'):
            inputs += [item, parts.pop(0)]
        elif item.startswith('-Wl,-rpath'):
            pass
        elif item.startswith('-') or not re.search(r'[/.]', item):  # an option, or what the one before it takes
            inputs.append(item)
        elif '.sdk/' in item:  # one of the system's, by its path on the machine that made this
            found = re.search(r'/([^/]+)\.framework', item) or re.search(r'/lib([^/]+)\.tbd$', item)
            inputs += ['-framework', found.group(1)] if '.framework' in item else ['-l' + found.group(1)]
        else:
            f = pathlib.Path(os.path.normpath(build / item))
            target = 'lib/' + f.name
            if (kit / target).exists() and (kit / target).read_bytes() != f.read_bytes():
                target = 'lib/' + re.sub(r'[^\w.]+', '_', item)
            if not (kit / target).exists():
                copy(f, kit / target)
            inputs.append('{kit}/' + target)
    if MAC:
        # Metal and MetalFX, only where macOS has them; $ is written $$ for ninja and with a backslash for the shell
        words = shlex.split(re.search(r'LINK_FLAGS = (.*)', link).group(1).replace('$$', '$').replace(chr(92) + '$', '$'))
        weak = [w for i, w in enumerate(words) if w == '-Xlinker' or i and words[i - 1] == '-Xlinker']
        link_flags = ['-O3', '-arch', ARCH, *weak, *[w for w in shard if w.startswith('-mmacosx-version-min')], '-Wl,-dead_strip', '-Wl,-x']
    else:
        link_flags = ['-O3', *sysroot, '-fuse-ld=lld', '-static-libstdc++', '-static-libgcc', '-pthread', '-s']
        take_toolchain(toolchain, compiler, llvm, top)

    # --- the translator reads the runtime's sources: which functions are written by hand
    for f in [*(ROOT / 'runtime/src').rglob('*'), *(ROOT / 'runtime/include').rglob('*')]:
        if f.is_file():
            copy(f, kit / 'port' / f.relative_to(ROOT))
    for f in (ROOT / 'projects/lyoko-rlkpfk').iterdir():
        copy(f, kit / 'port' / f.relative_to(ROOT))
    copy(fetch(NOD + ('nodtool-macos-' + ARCH if MAC else 'nodtool-linux-x86_64'), cache), kit / 'nodtool')
    (kit / 'nodtool').chmod(0o755)

    dol = re.search(r'sha256:\s*([0-9a-f]{64})', (ROOT / 'projects/lyoko-rlkpfk/recomp.yml').read_text('utf8')).group(1)
    (kit / 'kit.json').write_text(json.dumps({
        'Version': options.version, 'DolSha256': dol, 'Precompiled': '{kit}/port/runtime/include/guest_abi/guest_abi_pch.h',
        'ShardFlags': shard, 'RegistrationFlags': shard, 'DataFlags': data, 'BlobFlags': blobs, 'LinkFlags': link_flags, 'LinkInputs': inputs,
    }, indent=1), 'utf8')

    # --- next to the game
    assets = ROOT / 'runtime/assets'
    for source, target in (('default.toml',) * 2, ('dsp/dsp_coef.bin', 'dsp_coef.bin'), ('pipeline/initial_pipeline_cache.db', 'initial_pipeline_cache.db')):
        copy(assets / source, game / target)
    shutil.copytree(assets / 'wii', game / 'wii_bootstrap')
    shutil.copytree(assets / 'fonts', game / 'font')
    with zipfile.ZipFile(fetch(UPSCALER + ('macos.zip' if MAC else 'ubuntu.zip'), cache)) as z:
        for f in ('realesrgan-ncnn-vulkan', 'models/realesr-animevideov3-x4.bin', 'models/realesr-animevideov3-x4.param'):
            (game / 'upscale' / f).parent.mkdir(parents=True, exist_ok=True)
            (game / 'upscale' / f).write_bytes(z.read(next(n for n in z.namelist() if n.endswith(f))))
    upscaler = game / 'upscale/realesrgan-ncnn-vulkan'
    upscaler.chmod(0o755)
    if not MAC:
        for soname, f in libraries_of(upscaler).items():
            if not soname.startswith('libvulkan'):  # the system's: it belongs to the driver
                copy(f, game / 'upscale' / soname)
        run('patchelf', '--set-rpath', '$ORIGIN', upscaler)

    # --- the program that makes and starts it
    publish = out / f'setup-{system}'
    shutil.rmtree(publish, ignore_errors=True)
    runtime = ('osx-' if MAC else 'linux-') + ('arm64' if ARCH == 'arm64' else 'x64')
    run(options.dotnet, 'publish', ROOT / 'setup/CodeLyoko.csproj', '-c', 'Release', '-r', runtime, '-o', publish, f'-p:LyokoVersion={options.version}',
        '-p:IncludeNativeLibrariesForSelfExtract=false', '-v', 'q', '--nologo')
    for f in publish.iterdir():
        if f.name == 'CodeLyoko' or f.suffix in ('.so', '.dylib'):
            copy(f, binaries / f.name)
    (binaries / 'CodeLyoko').chmod(0o755)

    # --- texts
    launcher = json.loads((ROOT / 'recomplauncher.json').read_text('utf8'))
    launcher = {'$schema': launcher.pop('$schema'), 'format': launcher.pop('format'), 'repo': options.repo, **launcher}
    text = json.dumps(launcher, indent=2, ensure_ascii=False)
    program = 'Code Lyoko.app' if MAC else f'{name}.AppImage'
    text = text.replace('"CodeLyoko.exe"', json.dumps(program)).replace('{install}/Game/CodeLyokoQFI.exe', '{data}/Game/CodeLyokoQFI')
    text = text.replace('{install}/Game/built.txt', '{data}/Game/built.txt').replace('Windows language', "The system's language")
    launcher = json.loads(text)
    launcher['prepare']['options'] = [o for o in launcher['prepare']['options'] if 'windows' not in o.get('os', [])]
    launcher['settings'] = [s for s in launcher['settings'] if s['id'] not in ('upscaler', 'dlss', 'frame_generation', 'graphics_api')]
    (top / 'recomplauncher.json').write_text(json.dumps(launcher, indent=2, ensure_ascii=False) + '\n', 'utf8')
    texts = top if MAC else top / 'usr/share/doc/codelyoko'
    for f in ('LICENSE', 'THIRD-PARTY-NOTICES.md'):
        copy(ROOT / f, texts / f)
    sources = {d.name[:-4]: d for d in sorted((build / '_deps').glob('*-src'))}
    sources.update({d.name: d for d in sorted((ROOT / 'runtime/third_party').iterdir()) if d.is_dir()})
    sources.update({'aurora': ROOT / 'aurora-main', 'bc7enc': ROOT / 'third_party/bc7enc', 'rajdhani': assets / 'fonts'})
    for component, folder in sources.items():
        for f in folder.iterdir():
            if f.is_file() and re.match(r'(licen[sc]e|copying|copyright|notice|ofl|3rd-party)', f.name, re.I):
                copy(f, texts / 'licenses' / f'{component}-{f.name}')
    for f in (ROOT / 'packaging/licenses').iterdir():
        copy(f, texts / 'licenses' / f.name)

    if MAC:
        with open(app / 'Info.plist', 'wb') as f:
            plistlib.dump({
                'CFBundleName': 'Code Lyoko', 'CFBundleDisplayName': 'Code Lyoko', 'CFBundleIdentifier': 'codelyoko.qfi', 'CFBundleExecutable': 'CodeLyoko',
                'CFBundlePackageType': 'APPL', 'CFBundleShortVersionString': options.version, 'CFBundleVersion': options.version, 'CFBundleIconFile': 'CodeLyoko',
                'LSMinimumSystemVersion': re.search(r'version-min=([\d.]+)', ' '.join(shard) + ' version-min=13.0').group(1), 'NSHighResolutionCapable': True,
                'LSApplicationCategoryType': 'public.app-category.games',
            }, f)
        copy(ROOT / 'packaging/macos/CodeLyoko.icns', files / 'CodeLyoko.icns')
        run('codesign', '--force', '--deep', '--sign', '-', app.parent)  # without a certificate: only so that it can run at all
    else:
        copy(ROOT / 'packaging/linux/codelyoko.png', top / 'codelyoko.png')
        (top / '.DirIcon').symlink_to('codelyoko.png')
        (top / 'codelyoko.desktop').write_text('[Desktop Entry]\nType=Application\nName=Code Lyoko: Quest for Infinity\nExec=CodeLyoko\n'
                                               'Icon=codelyoko\nCategories=Game;\nTerminal=false\n')
        (top / 'AppRun').write_text('#!/bin/sh\nexec "$(dirname "$(readlink -f "$0")")/usr/bin/CodeLyoko" "$@"\n')
        (top / 'AppRun').chmod(0o755)

    package.check(top)
    everything = [f for f in top.rglob('*') if f.is_file() and not f.is_symlink()]
    print(f'{name}: {len(everything)} files, {sum(f.stat().st_size for f in everything) / 1e6:.0f} MB')
    if options.no_archive:
        return
    if MAC:
        archive = out / f'{name}.zip'
        archive.unlink(missing_ok=True)
        run('ditto', '-c', '-k', '--sequesterRsrc', top, archive)
    else:
        archive = out / f'{name}.AppImage'
        with tempfile.TemporaryDirectory() as folder:
            image = pathlib.Path(folder) / 'image'
            run('mksquashfs', top, image, '-root-owned', '-noappend', '-comp', 'zstd', '-Xcompression-level', '19', '-b', '1M', '-no-progress')
            archive.write_bytes(fetch(RUNTIME, cache).read_bytes() + image.read_bytes())
        archive.chmod(0o755)
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    (out / f'{archive.name}.sha256').write_text(f'{digest}  {archive.name}\n')
    print(f'{archive.name}: {archive.stat().st_size / 1e6:.0f} MB, sha256 {digest}')


def take_toolchain(toolchain, compiler, llvm, top):
    """clang, lld and the parts of glibc and GCC a program is linked with, so that nothing has to be installed."""
    taken = set()
    for program, others in ((compiler.resolve(), ('clang++',)), ((llvm / 'bin/lld').resolve(), ('ld.lld',))):
        copy(program, toolchain / 'bin' / program.name)
        run('patchelf', '--set-rpath', '$ORIGIN/../lib', toolchain / 'bin' / program.name)
        for other in others:
            (toolchain / 'bin' / other).symlink_to(program.name)
        for soname, f in libraries_of(program).items():
            if not (toolchain / 'lib' / soname).exists():
                copy(f, toolchain / 'lib' / soname)
                run('patchelf', '--set-rpath', '$ORIGIN', toolchain / 'lib' / soname)
                taken.add(f.resolve())
        taken.add(program)
    with tempfile.TemporaryDirectory() as folder:
        source = pathlib.Path(folder) / 'x.cpp'
        source.write_text('#include <string>\n#include <thread>\nint main() { std::thread([] { throw std::string("x"); }).join(); }\n')
        lines = subprocess.run([compiler, '-fuse-ld=lld', '-static-libstdc++', '-static-libgcc', '-pthread', '-Wl,--trace', '-ldl', '-lm', source, '-o',
                                pathlib.Path(folder) / 'x'], capture_output=True, text=True).stdout.split('\n')
    linked = {pathlib.Path(os.path.normpath(re.sub(r'\(.*', '', line))) for line in lines if line.startswith(('/usr/', '/lib'))}
    linked.update(pathlib.Path('/usr/lib/x86_64-linux-gnu') / f for f in ('libc.so', 'libm.so', 'libc.so.6', 'libm.so.6', 'libmvec.so.1', 'libc_nonshared.a', 'libdl.a',
                                                                          'libpthread.a', 'librt.a', 'ld-linux-x86-64.so.2', 'Scrt1.o', 'crti.o', 'crtn.o'))
    # clang knows a GCC by its crtbegin.o, also when it links with crtbeginS.o
    linked.update(f.with_name(n) for f in list(linked) if f.name == 'crtbeginS.o' for n in ('crtbegin.o', 'crtendS.o', 'libgcc.a', 'libgcc_eh.a'))
    if not any(f.name == 'libstdc++.a' for f in linked):
        sys.exit('the link of the compiler was not understood:\n' + '\n'.join(lines))
    for f in sorted(linked):
        if f.is_relative_to('/lib64'):
            continue  # the loader, which is put there below
        if f.is_relative_to('/lib'):
            f = pathlib.Path('/usr') / f.relative_to('/')
        copy(f, toolchain / 'sysroot' / f.relative_to('/'))
        taken.add(f.resolve())
    # glibc's libc.so and libm.so are texts that name files by /lib and /lib64
    for link, target in (('lib', 'usr/lib'), ('lib64', 'usr/lib64')):
        (toolchain / 'sysroot' / link).symlink_to(target)
    loader = toolchain / 'sysroot/usr/lib64/ld-linux-x86-64.so.2'
    loader.parent.mkdir(parents=True, exist_ok=True)
    loader.symlink_to('../lib/x86_64-linux-gnu/ld-linux-x86-64.so.2')

    # whose they are, their licenses, and where their source is
    packages = set()
    for f in taken | {pathlib.Path('/usr/include/stdio.h'), pathlib.Path('/usr/include/linux/errno.h')}:
        for candidate in (f, pathlib.Path(str(f).replace('/usr/lib/', '/lib/', 1))):
            found = subprocess.run(['dpkg', '-S', candidate], capture_output=True, text=True).stdout
            if found:
                packages.add(found.split(':')[0])
                break
    texts = top / 'usr/share/doc/codelyoko'
    listing = ['The compiler in usr/bin/kit/toolchain is made of files of these packages, unchanged except for where they look for each other.',
               'Their source: https://launchpad.net/ubuntu/+source/<source> (Ubuntu 22.04), https://launchpad.net/~ubuntu-toolchain-r/+archive/ubuntu/test',
               '(gcc-13) and https://apt.llvm.org/jammy/ (llvm-toolchain-20).', '']
    for p in sorted(packages):
        listing.append(run('dpkg-query', '-W', '-f', '${Package} ${Version}  (source ${source:Package})\n', p).strip())
        notice = pathlib.Path('/usr/share/doc') / p / 'copyright'
        if notice.exists():
            copy(notice, texts / 'licenses' / f'toolchain-{p}.txt')
    for f in ('GPL-3', 'LGPL-2.1', 'GPL-2'):
        copy(pathlib.Path('/usr/share/common-licenses') / f, texts / 'licenses' / f'{f}.txt')
    (texts / 'licenses/toolchain-packages.txt').write_text('\n'.join(listing) + '\n')


if __name__ == '__main__':
    main()
