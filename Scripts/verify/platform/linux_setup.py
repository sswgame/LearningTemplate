"""Linux 검증 도구를 sudo 없이 ~/lt-deps 에 푼다(`linux-verify setup` · `setup-dzn`) — Xvfb · 글꼴, GPU Vulkan(dzn)."""

from __future__ import annotations

import os
import pathlib
import subprocess
import sys

from common.tool_download import DOWNLOAD_STALL_TIMEOUT_SECONDS
from verify.platform.linux_run import DZN, FONT_DIR, HOME, PATH_LINUX, XVFB_ROOT, run_in_shell

XVFB_DEBS = ('git-lfs xvfb xserver-common x11-xkb-utils xkb-data libxfont2 libfontenc1 libunwind8 libxkbfile1 libxtst6 libgl1 libgl1-mesa-dri '
             'libtirpc3t64 libxshmfence1 libpixman-1-0 libxcvt0 libglvnd0 libgbm1 libepoxy0 libxau6 libxdmcp6').split()
DZN_MESA_VERSION = '26.3.3'
DZN_DEBS = ('directx-headers-dev libdrm-dev libdrm2 libpciaccess-dev libpciaccess0 libx11-dev libx11-xcb-dev libx11-xcb1 libxau-dev libxcb-dri2-0-dev '
            'libxcb-dri2-0 libxcb-dri3-0 libxcb-dri3-dev libxcb-glx0-dev libxcb-glx0 libxcb-keysyms1-dev libxcb-keysyms1 libxcb-present-dev '
            'libxcb-present0 libxcb-randr0-dev libxcb-randr0 libxcb-render0-dev libxcb-render0 libxcb-shape0-dev libxcb-shape0 libxcb-shm0-dev '
            'libxcb-shm0 libxcb-sync-dev libxcb-sync1 libxcb-xfixes0-dev libxcb-xfixes0 libxcb1-dev libxdmcp-dev libxext-dev libxext6 libxfixes-dev '
            'libxfixes3 libxrandr-dev libxrandr2 libxrender-dev libxrender1 libxshmfence-dev libxshmfence1 libxxf86vm-dev libxxf86vm1 meson '
            'python3-mako python3-markupsafe python3-packaging python3-yaml vulkan-tools x11proto-dev').split()
DZN_MESON_OPTIONS = ('-Dvulkan-drivers=microsoft-experimental -Dgallium-drivers= -Dplatforms=x11 -Dopengl=false -Dgles1=disabled -Dgles2=disabled '
                     '-Degl=disabled -Dglx=disabled -Dgbm=disabled -Dllvm=disabled -Dvideo-codecs= -Dxmlconfig=disabled -Dzstd=disabled '
                     '-Dbuild-tests=false -Dvalgrind=disabled -Dlibunwind=disabled -Dlmsensors=disabled -Dlibdir=lib -Dbuildtype=release')
# apt 문서는 Acquire::http::Timeout 의 기본값을 적지 않아 여기서 정한다. https://manpages.debian.org/trixie/apt/apt-transport-http.1.en.html
APT_DOWNLOAD = f'apt-get -o Acquire::http::Timeout={DOWNLOAD_STALL_TIMEOUT_SECONDS} -o Acquire::https::Timeout={DOWNLOAD_STALL_TIMEOUT_SECONDS} download'


def install_dependencies() -> int:
    os.makedirs(f'{HOME}/lt-deps/xvfb', exist_ok=True)
    for package in XVFB_DEBS:
        if run_in_shell(f'cd ~/lt-deps/xvfb && {APT_DOWNLOAD} {package}', stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode != 0:
            print('내려받지 못함:', package)
    run_in_shell('cd ~/lt-deps/xvfb && mkdir -p root && for d in *.deb; do dpkg -x "$d" root; done', check=True)
    binary = pathlib.Path(f'{XVFB_ROOT}/usr/bin/Xvfb').read_bytes()
    patched = pathlib.Path(f'{XVFB_ROOT}/usr/bin/Xvfb.p')
    if b'/usr/bin\x00' not in binary:   # 없는 자리를 바꾸면 조용히 원본과 같은 파일이 되고 xkbcomp 를 /usr/bin 에서 찾다 Xvfb 가 뜨지 못한다
        sys.exit('Xvfb 바이너리에 xkbcomp 폴더 문자열 /usr/bin 이 없다 - 이 판의 Xvfb 는 XVFB_DEBS 판을 맞춘 뒤 다시 깐다')
    patched.write_bytes(binary.replace(b'/usr/bin\x00', b'/tmp/xkb\x00'))
    patched.chmod(0o755)
    os.makedirs(FONT_DIR, exist_ok=True)
    os.makedirs(f'{HOME}/lt-deps/fontdeb', exist_ok=True)
    run_in_shell(f'cd ~/lt-deps/fontdeb && {APT_DOWNLOAD} fonts-liberation fonts-noto-cjk && mkdir -p root && for d in *.deb; do dpkg -x "$d" root; done', check=True, stdout=subprocess.DEVNULL)
    run_in_shell(f'find ~/lt-deps/fontdeb/root \\( -name "LiberationSans-*.ttf" -o -name "NotoSansCJK-Regular.ttc" \\) -exec cp -f {{}} {FONT_DIR}/ \\; && fc-cache -f', check=True)
    print(sorted(os.listdir(FONT_DIR)))
    return 0


def setup_dzn() -> int:
    """dzn(Mesa microsoft-experimental Vulkan)을 sudo 없이 짓는다: 빌드 의존 deb 를 풀고 Mesa 소스를 받아 meson 으로 ~/lt-deps/dzn/install 에 설치한다."""
    os.makedirs(f'{DZN}/deb', exist_ok=True)
    for package in DZN_DEBS:
        if run_in_shell(f'cd {DZN}/deb && {APT_DOWNLOAD} {package}', stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode != 0:
            print('내려받지 못함:', package)
    run_in_shell(f'cd {DZN}/deb && mkdir -p {DZN}/root && for d in *.deb; do dpkg -x "$d" {DZN}/root; done', check=True)
    source = f'{DZN}/src/mesa-{DZN_MESA_VERSION}'
    if not pathlib.Path(source).is_dir():
        run_in_shell(f'mkdir -p {DZN}/src && cd {DZN}/src && curl -sSfLO --connect-timeout {DOWNLOAD_STALL_TIMEOUT_SECONDS} --speed-limit 1 --speed-time {DOWNLOAD_STALL_TIMEOUT_SECONDS} https://archive.mesa3d.org/mesa-{DZN_MESA_VERSION}.tar.xz && tar xf mesa-{DZN_MESA_VERSION}.tar.xz', check=True)
    root = f'{DZN}/root/usr'
    env = dict(os.environ, PATH=f'{root}/bin:{PATH_LINUX}', PYTHONPATH=f'{root}/lib/python3/dist-packages',
               PKG_CONFIG_PATH=f'{root}/lib/x86_64-linux-gnu/pkgconfig:{root}/share/pkgconfig', CPATH=f'{root}/include',
               LIBRARY_PATH=f'{root}/lib/x86_64-linux-gnu', LD_LIBRARY_PATH=f'{root}/lib/x86_64-linux-gnu')
    run_in_shell(f'meson setup --wipe {DZN}/build {source} {DZN_MESON_OPTIONS} -Dprefix={DZN}/install || meson setup {DZN}/build {source} {DZN_MESON_OPTIONS} -Dprefix={DZN}/install',
                 env=env, check=True)
    run_in_shell(f'ninja -C {DZN}/build install', env=env, check=True)
    print('dzn:', f'{DZN}/install/share/vulkan/icd.d/dzn_icd.x86_64.json')
    return 0
