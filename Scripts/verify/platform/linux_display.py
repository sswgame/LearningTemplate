"""Linux 시나리오가 그릴 자리 — 체인마다 띄우는 Xvfb 화면, 드라이버(dzn · 소프트웨어) 환경 변수, 창 인자."""

from __future__ import annotations

import os
import pathlib
import socket
import sys

from common import app_arguments
from common.condition_wait import wait_until
from common.run_process import spawn_process
from common.time_limits import read_script_time_limit
from verify.platform.linux_run import DZN, FONT_DIR, FONT_FILE, HOME, PATH_LINUX, XVFB_ROOT, LinuxRun

SCREEN = '2560x1440x24'  # 체인의 큰 창이 화면 안에 들어오고, 실제 포인터가 창 밖 가운데에 머문다
WALL_SCALE = '4'  # 소프트웨어 렌더링이라 벽시계 시한을 늘린다(gv_scenarioWallScale)


def make_scenario_env(run: LinuxRun, display: int) -> dict[str, str]:
    # 검증 층(VK_LAYER_KHRONOS_validation)은 드라이버와 상관없이 같은 sudo 없는 사본을 쓴다 — 한쪽에만 주면 다른 쪽 체인이 "검증 층 없음" 경고로 진다.
    layer_libs = f'{HOME}/lt-deps/vl/usr/lib/x86_64-linux-gnu'
    env = dict(os.environ, PATH=PATH_LINUX, DISPLAY=f':{display}', VK_ADD_LAYER_PATH=f'{HOME}/lt-deps/vl/usr/share/vulkan/explicit_layer.d')
    if run.gpu == 'dzn':
        # dzn 은 libxcb-keysyms 등 시스템에 없는 xcb 라이브러리를 ~/lt-deps/dzn/root 에서 찾는다 — 빠지면 ICD 가 조용히 안 올라와 로더 확장 5 개만 보인다.
        env.update(GALLIUM_DRIVER='d3d12', VK_ICD_FILENAMES=f'{DZN}/install/share/vulkan/icd.d/dzn_icd.x86_64.json',
                   LD_LIBRARY_PATH=f'/usr/lib/wsl/lib:{DZN}/root/usr/lib/x86_64-linux-gnu:{layer_libs}')
    else:
        env.update(LIBGL_ALWAYS_SOFTWARE='1', GALLIUM_DRIVER='llvmpipe', VK_ICD_FILENAMES='/usr/share/vulkan/icd.d/lvp_icd.json',
                   LD_LIBRARY_PATH=layer_libs)
    env.pop('WAYLAND_DISPLAY', None)
    return env


def _is_x_display_listening(display: int) -> bool:
    """X 소켓이 연결을 받으면 참 — X 서버가 클라이언트를 받을 준비가 됐다(xdpyinfo 가 하는 연결과 같은 첫걸음).

    추상 소켓을 먼저 본다. WSLg 는 `/tmp/.X11-unix` 를 읽기 전용으로 올려 파일 소켓이 생기지 않고, Xlib · xcb 도 추상 소켓부터 붙는다.
    """
    for address in (f'\0/tmp/.X11-unix/X{display}', f'/tmp/.X11-unix/X{display}'):
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as probe:
            try:
                probe.connect(address)
                return True
            except OSError:
                continue
    return False


class Xvfb:
    """체인 동안 화면을 띄운다. 실행 파일에 박힌 xkbcomp 경로를 /tmp/xkb 로 고친 사본을 쓴다(setup)."""

    def __init__(self, display: int = 99) -> None:
        self.display = display

    def __enter__(self) -> Xvfb:
        if not pathlib.Path(f'{XVFB_ROOT}/usr/bin/Xvfb.p').exists():
            sys.exit('Xvfb 가 없다 - setup 을 먼저 돌린다')
        if not pathlib.Path(f'{FONT_DIR}/{FONT_FILE}').exists():
            sys.exit('글꼴이 없다 - setup 을 먼저 돌린다')
        try:
            os.symlink(f'{XVFB_ROOT}/usr/bin', '/tmp/xkb')
        except FileExistsError:
            pass  # 앞 실행이나 함께 뜨는 체인이 이미 만들었다
        env = dict(os.environ, PATH=f'{XVFB_ROOT}/usr/bin:{PATH_LINUX}', LD_LIBRARY_PATH=f'{XVFB_ROOT}/usr/lib/x86_64-linux-gnu')
        with open(f'/tmp/xvfb{self.display}.log', 'w', encoding='utf-8') as log:
            self.process = spawn_process([f'{XVFB_ROOT}/usr/bin/Xvfb.p', f':{self.display}', '-screen', '0', SCREEN, '-xkbdir', f'{XVFB_ROOT}/usr/share/X11/xkb', '-nolisten', 'tcp'],
                                         environment=env, stdout=log, stderr=log)
        # 준비는 X 소켓이 연결을 받는 때다. 앞 실행이 남긴 소켓 파일은 연결을 거부하므로 파일이 있는지로 보지 않는다.
        ready = wait_until(lambda: _is_x_display_listening(self.display), read_script_time_limit('_linuxXvfbStartSeconds'), stop=lambda: self.process.poll() is not None)
        if not ready or self.process.poll() is not None:
            self.__exit__()
            sys.exit(f'Xvfb 가 뜨지 못했다 - /tmp/xvfb{self.display}.log')
        return self

    def __exit__(self, *_: object) -> None:
        self.process.kill()
        self.process.wait()


def make_window_arguments() -> list[str]:
    """Xvfb 화면 왼쪽 위에 창을 두고, 소프트웨어 렌더링만큼 벽시계 시한을 늘린다."""
    return [app_arguments.option('WinX', 0), app_arguments.option('WinY', 0), app_arguments.variable('gv_scenarioWallScale', WALL_SCALE)]
