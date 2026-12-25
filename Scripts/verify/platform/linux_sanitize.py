"""새니타이저 Debug 단위 테스트와 퍼저(`linux-verify sanitize` · `fuzz`)."""

from __future__ import annotations

import os
import pathlib
import re

from verify.platform.linux_clone import configure_and_build, sync_clone
from verify.platform.linux_run import CLONE, VERIFY_LOGS, LinuxRun, finish_with_result_line, record_failure, record_unit_failures, run_in_shell

def sanitize(run: LinuxRun, arguments: list[str]) -> tuple[int, str]:
    """새니타이저 Debug 로 단위 테스트를 돈다(감사 P-8). ASan 은 묶음마다 한 번, TSan 은 주기로 — 수명 · 경쟁 결함의 자동 그물이다."""
    kind = arguments[0] if arguments else 'address'
    if kind not in ('address', 'thread'):
        return 2, f'sanitize 는 address 또는 thread 다: {kind}'
    sync_clone()
    preset = 'Linux-Debug-ASan' if kind == 'address' else 'Linux-Debug-TSan'
    build_dir = f'{CLONE}/build/{preset}'
    if configure_and_build(run, preset, ['App'], tsan=kind == 'thread') != 0:
        return 1, f'SANITIZE_FAILED={kind}'
    # 누수는 처음에는 끈다 — 기준선을 만든 뒤 켠다(감사 P-8 "detect_leaks=0 으로 시작"). 첫 오류에서 멈춰 보고를 읽게 한다.
    options = ('ASAN_OPTIONS=detect_leaks=0:halt_on_error=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1' if kind == 'address'
               else f'TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1:suppressions={CLONE}/Config/Verify/TsanSuppressions.txt')
    log = f'{VERIFY_LOGS}/lt.sanitize'
    rc = run_in_shell(f'rm -f {log}.json; cd {build_dir} && {options} ./Bin/App --test -unattended --test-report={log}.json > {log}.log 2>&1; rc=$?; '
               f'grep -E "case run|FAILED|ERROR: (Address|Thread)Sanitizer|runtime error|WARNING: ThreadSanitizer" {log}.log | head -n 20 | cut -c1-200; exit $rc').returncode
    if rc != 0:
        record_unit_failures(run, f'sanitize {kind}', f'{log}.log', f'cd {build_dir} && {options} ./Bin/App --test -unattended')
        return rc, f'SANITIZE_FAILED={kind} - {log}.log'
    # 퍼저는 ASan 묶음 끝에 타깃마다 30 초 — 클론은 위에서 이미 옮겼다.
    if kind == 'address' and finish_with_result_line(run, 'FUZZ_FAILED', lambda fuzz_run, names: _run_fuzz(fuzz_run, names, FUZZ_SMOKE_SECONDS, sync=False), []) != 0:
        return 1, 'SANITIZE_FAILED=fuzz'
    return 0, f'SANITIZE_OK={kind}'


FUZZ_SMOKE_SECONDS = 30  # sanitize 끝의 타깃별 시간 — 셋이면 1.5 분(sanitize 단계 합 5 분 안)
FUZZ_FAILURE = re.compile(r'ERROR: (AddressSanitizer|LeakSanitizer|libFuzzer)|runtime error:|deadly signal')
FUZZ_MODULES = re.compile(r'Loaded (\d+) modules')


def evaluate_fuzz_log(text: str) -> str | None:
    """퍼저 로그 하나의 판정입니다. 크래시 · 새니타이저 보고면 그 줄, 커버리지가 실행 파일에만 닿으면(Loaded 모듈 < 2 — 심볼 숨김 결함) 그 까닭, 아니면 None."""
    failure = FUZZ_FAILURE.search(text)
    if failure:
        return failure.group(0)
    loaded = FUZZ_MODULES.search(text)
    if not loaded or int(loaded.group(1)) < 2:
        return 'coverage reaches only the executable (Loaded modules < 2) - is --exclude-libs hiding the libFuzzer callbacks?'
    return None


def _run_fuzz(run: LinuxRun, names: list[str], seconds: int, sync: bool = True) -> tuple[int, str]:
    """Linux-Fuzz 를 짓고 타깃마다 seconds 초 돌린다. 자라는 말뭉치는 빌드 폴더의 Bin/Fuzz/<이름>(커밋하지 않는다), 씨앗은 Test/Integration/Fuzz/Seeds/<이름>."""
    if sync:
        sync_clone()
    seeds_root = pathlib.Path(f'{CLONE}/Test/Integration/Fuzz/Seeds')
    names = names or sorted(path.name for path in seeds_root.iterdir() if path.is_dir())
    if configure_and_build(run, 'Linux-Fuzz', [f'Fuzz_{name}' for name in names]) != 0:
        return 1, 'FUZZ_FAILED'
    build_dir = f'{CLONE}/build/Linux-Fuzz'
    failed = []
    for name in names:
        corpus = f'{build_dir}/Bin/Fuzz/{name}'
        log = f'{VERIFY_LOGS}/lt.fuzz.{name}.log'
        os.makedirs(corpus, exist_ok=True)
        # 자라는 말뭉치를 앞에 둔다 — libFuzzer 는 첫 폴더에 새 입력을 쓴다(씨앗 폴더를 더럽히지 않는다).
        # 엔진은 공유 ASan 런타임(libclang_rt.asan.so)으로 짓는다 — 퍼저 실행 파일은 그 런타임을 먼저 싣지 않아 "ASan runtime does not come first" 로 바로 멈췄다. 런타임을 앞에 싣는다.
        preload = f'$(ls {CLONE}/Tools/LLVM/lib/clang/*/lib/x86_64-unknown-linux-gnu/libclang_rt.asan.so | head -n 1)'
        run_in_shell(f'cd {build_dir}/Bin && LD_PRELOAD={preload} ASAN_OPTIONS=detect_leaks=0:abort_on_error=1 ./Fuzz_{name} -max_total_time={seconds} {corpus} {seeds_root / name} > {log} 2>&1')
        reason = evaluate_fuzz_log(pathlib.Path(log).read_text(encoding='utf-8', errors='replace'))
        print(f'fuzz {name}: {"ok" if reason is None else reason} - {log}')
        if reason is not None:
            failed.append(name)
            record_failure(run, f'Fuzz_{name}', 'Fuzz', reason, log, run.make_command('fuzz', name))
    if failed:
        return 1, 'FUZZ_FAILED=' + ','.join(failed)
    return 0, 'FUZZ_OK'


def fuzz(run: LinuxRun, arguments: list[str]) -> tuple[int, str]:
    """fuzz [이름…] [--minutes N] — 밤새 도는 러너가 없을 때 손으로 오래 돌리는 입구다(러너는 사용자 결정)."""
    minutes = 0.5
    if '--minutes' in arguments:
        index = arguments.index('--minutes')
        minutes = float(arguments[index + 1])
        arguments = arguments[:index] + arguments[index + 2:]
    return _run_fuzz(run, arguments, max(1, int(minutes * 60)))
