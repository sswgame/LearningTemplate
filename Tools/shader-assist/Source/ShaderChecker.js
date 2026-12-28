'use strict';

/**
 * @file ShaderChecker.js
 * @brief 저장한 셰이더를 `py -3 -m Scripts shader-syntax-check --files … --report …` 로 돌리고 결과를 모읍니다. VS Code 를 모르므로 테스트가 그대로 부릅니다.
 * @details 한 번에 하나만 돕니다. 도는 중에 또 저장하면 그 실행을 끊고, 끊은 실행의 파일과 새 파일을 함께 다시 돌립니다(먼저 저장한 파일이 검사 없이 넘어가지 않게).
 */

const childProcess = require('child_process');
const fs = require('fs');
const os = require('os');
const path = require('path');

const kCheckCommand = Object.freeze([...(process.platform === 'win32' ? ['py', '-3'] : ['python3']), '-m', 'Scripts', 'shader-syntax-check']);

/** @brief 검사를 시작하지 못한 까닭 한 줄입니다: 명령이 찍은 첫 안내 줄, 없으면 마지막 줄(파이썬 예외는 끝 줄에 까닭이 있다). */
function findFailureReason(output) {
    const lineList = output.split(/\r?\n/).map((line) => line.trim()).filter((line) => line !== '');
    return lineList.find((line) => line.startsWith('[shader-syntax')) || lineList[lineList.length - 1] || 'the check printed nothing';
}

/** @brief 자식과 그 자손(dxc · App)을 끝냅니다. 직계만 끝내면 py 실행기 아래 파이썬과 컴파일러가 남습니다. */
function killTreeInternal(child) {
    if (child.pid === undefined || child.exitCode !== null)
        return;
    if (process.platform === 'win32')
        childProcess.spawn('taskkill', ['/T', '/F', '/PID', String(child.pid)], { windowsHide: true, stdio: 'ignore' }).on('error', () => child.kill());
    else
        process.kill(-child.pid, 'SIGKILL');
}

/**
 * @brief 본 작업 폴더의 App 이 쓰는 컴파일 계획(`shader-syntax-check --write-plan`)을 읽습니다. 쓰지 못했으면 명령이 찍은 까닭으로 던집니다.
 * @param command 검사 명령(테스트가 바꿔 끼운다)입니다.
 */
async function readCompilePlan(root, [executable, ...argumentList] = kCheckCommand) {
    const workFolder = await fs.promises.mkdtemp(path.join(os.tmpdir(), 'sw-shader-assist-'));
    try {
        const planPath = path.join(workFolder, 'plan.json');
        const output = await new Promise((resolve) => childProcess.execFile(executable, [...argumentList, '--write-plan', planPath], { cwd: root, windowsHide: true, maxBuffer: 1 << 24 },
            (error, stdout, stderr) => resolve(`${stdout}${stderr}${error !== null && error.code === 'ENOENT' ? `${executable}: ${error.message}\n` : ''}`)));
        const planText = await fs.promises.readFile(planPath, 'utf8').catch(() => null);
        if (planText === null)
            throw new Error(findFailureReason(output));
        return JSON.parse(planText);
    } finally {
        await fs.promises.rm(workFolder, { recursive: true, force: true, maxRetries: 10, retryDelay: 100 }).catch(() => {});
    }
}

class ShaderChecker {
    /**
     * @param root 저장소 루트입니다. @param command 검사 명령(테스트가 바꿔 끼운다)입니다.
     * @param onDidChange 상태가 바뀔 때마다 부릅니다: `{ bRunning, reason, unreachedList, output }`. `reason` 은 마지막 검사를 하지 못한 까닭이고, 했으면 null 입니다.
     */
    constructor(root, onDidChange, command = kCheckCommand) {
        this.root = root;
        this._onDidChange = onDidChange;
        this._command = command;
        /** @brief 진입점 셰이더 → 그 셰이더의 마지막 검사에서 나온 보고 줄들입니다. */
        this._sourceRowMap = new Map();
        this._pendingSet = new Set();
        this._child = null;
        this._bCancelled = false;
        this._bDisposed = false;
        /** @brief 도는 검사입니다. 없으면 null 입니다. */
        this.running = null;
    }

    /** @brief 파일을 검사합니다. 도는 검사가 있으면 끊고 함께 다시 돕니다. */
    request(filePath) {
        this._pendingSet.add(filePath);
        if (this.running === null)
            this.running = this._drain().finally(() => { this.running = null; });
        else
            this._cancel();
    }

    async dispose() {
        this._bDisposed = true;
        this._cancel();
        await this.running;
    }

    /**
     * @brief 지금 아는 진단 `[{ path, line, column, severity, message, sourceList, variantList }]` 입니다.
     * @details 공용 헤더의 오류는 그것을 include 하는 셰이더마다 나오므로 자리와 글이 같으면 하나로 합칩니다.
     */
    getDiagnostics() {
        const diagnosticMap = new Map();
        for (const [source, rows] of this._sourceRowMap) {
            for (const { path: filePath, line, column, severity, message, variants } of rows) {
                const key = JSON.stringify([filePath, line, column, severity, message]);
                if (!diagnosticMap.has(key))
                    diagnosticMap.set(key, { path: filePath, line, column, severity, message, sourceList: [], variantList: [] });
                diagnosticMap.get(key).sourceList.push(source);
                diagnosticMap.get(key).variantList.push(...variants);
            }
        }
        return Array.from(diagnosticMap.values());
    }

    _cancel() {
        this._bCancelled = true;
        if (this._child !== null)
            killTreeInternal(this._child);
    }

    async _drain() {
        while (this._pendingSet.size > 0 && !this._bDisposed) {
            const fileList = Array.from(this._pendingSet);
            this._pendingSet.clear();
            this._bCancelled = false;
            this._onDidChange({ bRunning: true, reason: null, unreachedList: [], output: '' });
            const { report, output } = await this._run(fileList);
            if (this._bCancelled) {
                fileList.forEach((filePath) => this._pendingSet.add(filePath));
                continue;
            }
            for (const source of report === null ? [] : report.sources)
                this._sourceRowMap.set(source, report.diagnostics.filter((row) => row.source === source));
            for (const source of Array.from(this._sourceRowMap.keys()).filter((known) => !fs.existsSync(known)))
                this._sourceRowMap.delete(source);   // 지우거나 옮긴 셰이더는 다시 검사될 일이 없다
            this._onDidChange({ bRunning: false, reason: report === null ? findFailureReason(output) : null, unreachedList: report === null ? [] : report.unreached, output });
        }
    }

    /** @brief 명령 한 번입니다. 끝까지 돌지 못했으면 `report` 가 null 입니다. 작업 폴더는 여기서 지웁니다(끊긴 파이썬은 자기 임시 폴더를 지우지 못한다). */
    async _run(fileList) {
        const workFolder = await fs.promises.mkdtemp(path.join(os.tmpdir(), 'sw-shader-assist-'));
        try {
            const reportPath = path.join(workFolder, 'report.json');
            const output = this._bCancelled ? '' : await this._spawn([...this._command, '--files', ...fileList, '--report', reportPath]);
            const reportText = await fs.promises.readFile(reportPath, 'utf8').catch((error) => {
                if (error.code === 'ENOENT')
                    return null;
                throw error;
            });
            return { report: reportText === null || this._bCancelled ? null : JSON.parse(reportText), output };
        } catch (error) {
            return { report: null, output: String(error.stack || error) };
        } finally {
            await fs.promises.rm(workFolder, { recursive: true, force: true, maxRetries: 10, retryDelay: 100 }).catch(() => {});   // 백신 등이 쥔 파일은 임시 폴더에 남는다
        }
    }

    _spawn([executable, ...argumentList]) {
        return new Promise((resolve) => {
            const child = childProcess.spawn(executable, argumentList, { cwd: this.root, windowsHide: true, detached: process.platform !== 'win32', stdio: ['ignore', 'pipe', 'pipe'] });
            this._child = child;
            const chunks = [];
            child.stdout.on('data', (chunk) => chunks.push(chunk));
            child.stderr.on('data', (chunk) => chunks.push(chunk));
            child.on('error', (error) => chunks.push(Buffer.from(`${executable}: ${error.message}\n`)));
            child.on('close', () => {   // exit 가 아니라 close — 출력을 물려받은 자손까지 끝나야 작업 폴더를 지울 수 있다
                this._child = null;
                resolve(Buffer.concat(chunks).toString('utf8'));
            });
        });
    }
}

module.exports = {
    kCheckCommand,
    findFailureReason,
    readCompilePlan,
    ShaderChecker,
};
