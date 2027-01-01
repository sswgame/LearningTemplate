'use strict';

/**
 * @file ShaderCheckerTest.js
 * @brief 저장할 때 검사 테스트입니다 — 겹친 저장, 보고 합치기, 검사하지 못한 까닭, 그리고 진짜 `shader-syntax-check` 로 오류가 있는 임시 셰이더를 컴파일하기.
 */

const assert = require('node:assert/strict');
const childProcess = require('child_process');
const fs = require('fs');
const os = require('os');
const path = require('path');
const test = require('node:test');

const { kCheckCommand, findFailureReason, ShaderChecker } = require('../Source/ShaderChecker');

const kRepositoryRoot = path.resolve(__dirname, '../../..');

function makeFolder(context) {
    const folder = fs.realpathSync.native(fs.mkdtempSync(path.join(os.tmpdir(), 'shader-assist-test-')));
    context.after(() => fs.rmSync(folder, { recursive: true, force: true, maxRetries: 10 }));
    return folder;
}

/** @brief 검사 명령 자리에 끼울 가짜입니다. @p body 는 `files` · `reportPath` · `fs` · `path` 를 쓰는 본문입니다. */
function makeFakeCommand(folder, body) {
    const scriptPath = path.join(folder, 'fake.js');
    fs.writeFileSync(scriptPath, `const fs = require('fs'); const path = require('path');
const list = process.argv.slice(2); const files = list.slice(list.indexOf('--files') + 1, list.indexOf('--report')); const reportPath = list[list.indexOf('--report') + 1];
${body}`);
    return [process.execPath, scriptPath];
}

function makeChecker(root, command) {
    const listState = [];
    return { checker: new ShaderChecker(root, (state) => listState.push(state), command), listState };
}

async function waitUntil(predicate, description) {
    for (const startTime = Date.now(); Date.now() - startTime < 20000; await new Promise((resolve) => setTimeout(resolve, 20))) {
        if (predicate())
            return;
    }
    throw new Error(`기다리다 시한을 넘겼다: ${description}`);
}

function isAlive(pid) {
    try {
        process.kill(pid, 0);
        return true;
    } catch {
        return false;
    }
}

test('a save during a run stops that run and checks both files', async (context) => {
    const folder = makeFolder(context);
    const logPath = path.join(folder, 'log.txt');
    // 첫 실행은 손자를 띄우고 멈춰 있다. 끊으면 손자도 끝나고 작업 폴더도 지워져야 한다.
    const { checker, listState } = makeChecker(folder, makeFakeCommand(folder, `
if (files.length === 1) {
    const child = require('child_process').spawn(process.execPath, ['-e', 'setInterval(() => {}, 1000)'], { stdio: 'inherit' });
    fs.writeFileSync(path.join(path.dirname(reportPath), 'left.bin'), 'x');
    fs.writeFileSync(${JSON.stringify(logPath)}, JSON.stringify([process.pid, child.pid, path.dirname(reportPath)]));
    setInterval(() => {}, 1000);
} else {
    fs.writeFileSync(reportPath, JSON.stringify({ sources: files, unreached: [], diagnostics: [] }));
}`));
    checker.request('a.hlsl');
    await waitUntil(() => fs.existsSync(logPath) && fs.readFileSync(logPath, 'utf8').endsWith(']'), '첫 실행이 뜬다');
    const [pid, childPid, workFolder] = JSON.parse(fs.readFileSync(logPath, 'utf8'));
    checker.request('b.hlsl');
    await checker.running;
    assert.deepEqual([isAlive(pid), isAlive(childPid), fs.existsSync(workFolder)], [false, false, false]);
    assert.deepEqual(listState.map(({ bRunning, reason }) => [bRunning, reason]), [[true, null], [true, null], [false, null]]);
});

test('dispose stops the run and does not start another', async (context) => {
    const folder = makeFolder(context);
    const { checker, listState } = makeChecker(folder, makeFakeCommand(folder, 'setInterval(() => {}, 1000);'));
    checker.request('a.hlsl');
    await checker.dispose();
    assert.deepEqual(listState.map(({ bRunning }) => bRunning), [true]);
});

test('results replace the last results of the same shaders only, and one header error is one diagnostic', async (context) => {
    const folder = makeFolder(context);
    const [first, second, header] = ['a.hlsl', 'b.hlsl', 'h.hlsli'].map((name) => path.join(folder, name));
    [first, second, header].forEach((filePath) => fs.writeFileSync(filePath, ''));
    const nextReportPath = path.join(folder, 'next.json');
    const { checker } = makeChecker(folder, makeFakeCommand(folder, `fs.copyFileSync(${JSON.stringify(nextReportPath)}, reportPath);`));
    const check = async (sources, diagnostics) => {
        fs.writeFileSync(nextReportPath, JSON.stringify({ sources, unreached: [], diagnostics }));
        checker.request(header);
        await checker.running;
        return checker.getDiagnostics().map(({ path: filePath, message, listSource, listVariant }) => [path.basename(filePath), message, listSource.length, listVariant.length]);
    };
    const makeRow = (source, filePath, message) => ({ source, path: filePath, line: 3, column: 2, severity: 'error', message, variants: ['[vk] PSMain (ps)', '[vk] VSMain (vs)'] });
    assert.deepEqual(await check([first, second], [makeRow(first, header, 'x'), makeRow(second, header, 'x'), makeRow(second, second, 'y')]), [['h.hlsli', 'x', 2, 4], ['b.hlsl', 'y', 1, 2]]);
    assert.deepEqual(await check([first], []), [['h.hlsli', 'x', 1, 2], ['b.hlsl', 'y', 1, 2]]);
    fs.rmSync(second);
    assert.deepEqual(await check([first], []), []);
});

test('a command that cannot start says why', async (context) => {
    const { checker, listState } = makeChecker(makeFolder(context), ['no-such-command-sw']);
    checker.request('a.hlsl');
    await checker.running;
    assert.match(listState[1].reason, /no-such-command-sw/);
    assert.equal(findFailureReason('warning: old plan\nerror: no App\nshader-syntax-check 실패 0초 · 문제 1\n'), 'error: no App');
    assert.equal(findFailureReason('Traceback\n  File "x"\nValueError: bad\n'), 'ValueError: bad');
});

const kIsPythonFound = childProcess.spawnSync(kCheckCommand[0], ['--version'], { windowsHide: true }).status === 0;

test('without a built App the real command reports why there is no compile plan', { skip: !kIsPythonFound && 'Python 이 없다' }, async () => {
    const { checker, listState } = makeChecker(kRepositoryRoot, [...kCheckCommand, '--preset', 'No-Such-Preset']);
    checker.request('Content/any.hlsli');
    await checker.running;
    assert.match(listState[1].reason, /^error: .*No-Such-Preset.*App/);
    assert.deepEqual(checker.getDiagnostics(), []);
});

/** @brief 본 작업 폴더의 dxc 입니다(워크트리에는 build 가 없다). */
function findDxc() {
    const result = childProcess.spawnSync('git', ['rev-parse', '--path-format=absolute', '--git-common-dir'], { cwd: kRepositoryRoot, encoding: 'utf8', windowsHide: true });
    return result.status === 0 ? path.join(result.stdout.trim(), '../build/vcpkg_installed/x64-windows/tools/directx-dxc/dxc.exe') : '';
}

test('the real command places the error of a temporary shader', { skip: !(kIsPythonFound && fs.existsSync(findDxc())) && 'Python 이나 본 작업 폴더의 dxc 가 없다' }, async (context) => {
    const folder = makeFolder(context);
    const header = path.join(folder, 'inc.hlsli');
    const source = path.join(folder, 'broken.hlsl');
    fs.writeFileSync(header, 'float4 f()\n{\n    return undefined_in_header;\n}\n');
    fs.writeFileSync(source, '#include "inc.hlsli"\nfloat4 PSMain() : SV_Target\n{\n    return f() + undefined_in_source;\n}\n');
    // App 을 띄우지 않게 이 셰이더 하나의 컴파일 계획을 준다(칸은 C++ ShaderBatchCooker::writeCompilePlan 과 같다).
    const planPath = path.join(folder, 'plan.json');
    fs.writeFileSync(planPath, JSON.stringify({
        includeRoots: ['engine/shaders'], engineDefines: [], stages: { ps: { macro: 'SW_SHADER_STAGE_PIXEL', entry: 'PSMain' } }, formats: { vk: { ps: ['dxc', '-T', 'ps_6_0', '-spirv'] } },
        formatDefines: { vk: [] }, wgslFormat: 'web', pixelStage: 'ps', tint: [], requests: [{ source, entry: '', stage: 'ps', defines: ['A=1'], formats: ['vk'] }],
    }));
    const { checker, listState } = makeChecker(kRepositoryRoot, [...kCheckCommand, '--plan', planPath]);
    checker.request(header);   // 헤더를 저장하면 그것을 include 하는 셰이더를 컴파일한다
    await checker.running;
    assert.equal(listState[1].reason, null, listState[1].output);
    assert.deepEqual(checker.getDiagnostics().filter(({ message }) => message.includes('undefined_in')).map(({ path: filePath, line, column, severity, listVariant }) => [filePath, line, column, severity, listVariant]),
        [[header, 3, 12, 'error', ['[vk] PSMain (ps) A=1']], [source, 4, 18, 'error', ['[vk] PSMain (ps) A=1']]]);
});
