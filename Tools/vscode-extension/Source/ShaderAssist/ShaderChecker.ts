/**
 * @file ShaderChecker.ts
 * @brief 저장한 셰이더를 `py -3 -m Scripts shader-syntax-check --files … --report …` 로 돌리고 결과를 모읍니다. VS Code 를 모르므로 테스트가 그대로 부릅니다.
 * @details 한 번에 하나만 돕니다. 도는 중에 또 저장하면 그 실행을 끊고, 끊은 실행의 파일과 새 파일을 함께 다시 돌립니다(먼저 저장한 파일이 검사 없이 넘어가지 않게).
 */

import * as childProcess from 'child_process';
import * as fs from 'fs';
import * as os from 'os';
import * as path from 'path';

import { ignoreMissing } from '../Common/FileScan';
import type { CompilePlan } from './ServerConfig';

/** @brief 검사 보고(JSON)의 진단 줄입니다. */
interface CheckRow { source: string; path: string; line: number; column: number; severity: string; message: string; variants: string[] }
interface CheckReport { sources: string[]; diagnostics: CheckRow[]; unreached: string[] }
/** @brief 검사의 상태입니다. `reason` 은 마지막 검사를 하지 못한 까닭이고, 했으면 null 입니다. */
export interface CheckState { bRunning: boolean; reason: string | null; listUnreached: string[]; output: string }
/** @brief 자리와 글이 같은 진단 하나와, 그것이 나온 셰이더 · 변형들입니다. */
export interface ShaderDiagnostic { path: string; line: number; column: number; severity: string; message: string; listSource: string[]; listVariant: string[] }

export const kCheckCommand: readonly string[] = [...(process.platform === 'win32' ? ['py', '-3'] : ['python3']), '-m', 'Scripts', 'shader-syntax-check'];

/** @brief 검사를 시작하지 못한 까닭 한 줄입니다: 명령이 찍은 첫 오류 줄(`error: …`), 없으면 마지막 줄(파이썬 예외는 끝 줄에 까닭이 있다). */
export function findFailureReason(output: string): string {
    const listLine = output.split(/\r?\n/).map((line) => line.trim()).filter((line) => line !== '');
    return listLine.find((line) => line.startsWith('error: ')) ?? listLine[listLine.length - 1] ?? '검사가 아무것도 찍지 않았습니다';
}

/** @brief 자식과 그 자손(dxc · App)을 끝냅니다. 직계만 끝내면 py 실행기 아래 파이썬과 컴파일러가 남습니다. */
function killTree(child: childProcess.ChildProcess): void {
    if (child.pid === undefined || child.exitCode !== null)
        return;
    if (process.platform === 'win32')
        childProcess.spawn('taskkill', ['/T', '/F', '/PID', String(child.pid)], { windowsHide: true, stdio: 'ignore' }).on('error', () => child.kill());
    else
        process.kill(-child.pid, 'SIGKILL');
}

/** @brief 임시 작업 폴더를 만들어 @p run 에 넘기고 끝나면 지웁니다. 백신 등이 쥔 파일은 임시 폴더에 남습니다. */
async function withWorkFolder<T>(run: (workFolder: string) => Promise<T>): Promise<T> {
    const workFolder = await fs.promises.mkdtemp(path.join(os.tmpdir(), 'sw-shader-assist-'));
    try {
        return await run(workFolder);
    } finally {
        await fs.promises.rm(workFolder, { recursive: true, force: true, maxRetries: 10, retryDelay: 100 }).catch(() => {});
    }
}

/**
 * @brief 본 작업 폴더의 App 이 쓰는 컴파일 계획(`shader-syntax-check --write-plan`)을 읽습니다. 쓰지 못했으면 명령이 찍은 까닭으로 던집니다.
 * @param command 검사 명령(테스트가 바꿔 끼운다)입니다.
 */
export function readCompilePlan(root: string, [executable, ...listArgument]: readonly string[] = kCheckCommand): Promise<CompilePlan> {
    return withWorkFolder(async (workFolder) => {
        const planPath = path.join(workFolder, 'plan.json');
        const output = await new Promise<string>((resolve) => childProcess.execFile(executable, [...listArgument, '--write-plan', planPath], { cwd: root, windowsHide: true, maxBuffer: 1 << 24 },
            (error, stdout, stderr) => resolve(`${stdout}${stderr}${error?.code === 'ENOENT' ? `${executable}: ${error.message}\n` : ''}`)));
        const planText = await ignoreMissing(fs.promises.readFile(planPath, 'utf8'));
        if (planText === null)
            throw new Error(findFailureReason(output));
        return JSON.parse(planText) as CompilePlan;
    });
}

export class ShaderChecker {
    /** @brief 진입점 셰이더 → 그 셰이더의 마지막 검사에서 나온 보고 줄들입니다. */
    private readonly _mapSourceRow = new Map<string, CheckRow[]>();
    private readonly _uniquePending = new Set<string>();
    private _child: childProcess.ChildProcess | null = null;
    private _bCancelled = false;
    private _bDisposed = false;
    /** @brief 도는 검사입니다. 없으면 null 입니다. */
    running: Promise<void> | null = null;

    /** @param _onDidChange 상태가 바뀔 때마다 부릅니다. @param _command 검사 명령(테스트가 바꿔 끼운다)입니다. */
    constructor(readonly root: string, private readonly _onDidChange: (state: CheckState) => void, private readonly _command: readonly string[] = kCheckCommand) {}

    /** @brief 파일을 검사합니다. 도는 검사가 있으면 끊고 함께 다시 돕니다. */
    request(filePath: string): void {
        this._uniquePending.add(filePath);
        if (this.running === null)
            this.running = this._drain().finally(() => { this.running = null; });
        else
            this._cancel();
    }

    async dispose(): Promise<void> {
        this._bDisposed = true;
        this._cancel();
        await this.running;
    }

    /**
     * @brief 지금 아는 진단입니다.
     * @details 공용 헤더의 오류는 그것을 include 하는 셰이더마다 나오므로 자리와 글이 같으면 하나로 합칩니다.
     */
    getDiagnostics(): ShaderDiagnostic[] {
        const mapDiagnostic = new Map<string, ShaderDiagnostic>();
        for (const [source, listRow] of this._mapSourceRow) {
            for (const { path: filePath, line, column, severity, message, variants } of listRow) {
                const key = JSON.stringify([filePath, line, column, severity, message]);
                const diagnostic = mapDiagnostic.get(key) ?? mapDiagnostic.set(key, { path: filePath, line, column, severity, message, listSource: [], listVariant: [] }).get(key)!;
                diagnostic.listSource.push(source);
                diagnostic.listVariant.push(...variants);
            }
        }
        return Array.from(mapDiagnostic.values());
    }

    private _cancel(): void {
        this._bCancelled = true;
        if (this._child !== null)
            killTree(this._child);
    }

    private async _drain(): Promise<void> {
        while (this._uniquePending.size > 0 && !this._bDisposed) {
            const listFile = Array.from(this._uniquePending);
            this._uniquePending.clear();
            this._bCancelled = false;
            this._onDidChange({ bRunning: true, reason: null, listUnreached: [], output: '' });
            const { report, output } = await this._run(listFile);
            if (this._bCancelled) {
                listFile.forEach((filePath) => this._uniquePending.add(filePath));
                continue;
            }
            for (const source of report?.sources ?? [])
                this._mapSourceRow.set(source, report!.diagnostics.filter((row) => row.source === source));
            for (const source of Array.from(this._mapSourceRow.keys()).filter((known) => !fs.existsSync(known)))
                this._mapSourceRow.delete(source);   // 지우거나 옮긴 셰이더는 다시 검사될 일이 없다
            this._onDidChange({ bRunning: false, reason: report === null ? findFailureReason(output) : null, listUnreached: report?.unreached ?? [], output });
        }
    }

    /** @brief 명령 한 번입니다. 끝까지 돌지 못했으면 `report` 가 null 입니다. 작업 폴더는 여기서 지웁니다(끊긴 파이썬은 자기 임시 폴더를 지우지 못한다). */
    private async _run(listFile: readonly string[]): Promise<{ report: CheckReport | null; output: string }> {
        try {
            return await withWorkFolder(async (workFolder) => {
                const reportPath = path.join(workFolder, 'report.json');
                const output = this._bCancelled ? '' : await this._spawn([...this._command, '--files', ...listFile, '--report', reportPath]);
                const reportText = await ignoreMissing(fs.promises.readFile(reportPath, 'utf8'));
                return { report: reportText === null || this._bCancelled ? null : JSON.parse(reportText) as CheckReport, output };
            });
        } catch (error) {
            return { report: null, output: String((error as Error).stack ?? error) };
        }
    }

    private _spawn([executable, ...listArgument]: readonly string[]): Promise<string> {
        return new Promise((resolve) => {
            const child = childProcess.spawn(executable, listArgument, { cwd: this.root, windowsHide: true, detached: process.platform !== 'win32', stdio: ['ignore', 'pipe', 'pipe'] });
            this._child = child;
            const listChunk: Buffer[] = [];
            child.stdout.on('data', (chunk) => listChunk.push(chunk));
            child.stderr.on('data', (chunk) => listChunk.push(chunk));
            child.on('error', (error) => listChunk.push(Buffer.from(`${executable}: ${error.message}\n`)));
            child.on('close', () => {   // exit 가 아니라 close — 출력을 물려받은 자손까지 끝나야 작업 폴더를 지울 수 있다
                this._child = null;
                resolve(Buffer.concat(listChunk).toString('utf8'));
            });
        });
    }
}
