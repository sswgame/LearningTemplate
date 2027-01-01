// 테스트용 Host: 실제 clangd 를 stdio LSP 로 띄운다.
// 프로토콜: https://microsoft.github.io/language-server-protocol/specifications/lsp/3.17/specification/
import { ChildProcessWithoutNullStreams, spawn } from 'node:child_process';
import { existsSync, readdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { Host } from '../../../Source/ClangdAssist/Host';

/** VS Code 의 `Uri.toString()` 과 같은 드라이브 꼴(`file:///c%3A/…`). */
const normalizeUri = (uri: string): string =>
    uri.replace(/^file:\/\/\/([A-Za-z])(?::|%3[Aa])/, (_, drive: string) => `file:///${drive.toLowerCase()}%3A`);

/** CLANGD_PATH, 없으면 vscode-clangd 가 받아 둔 것. 둘 다 없으면 던진다(건너뛰면 아무것도 보지 않은 채 통과한다). */
export function findClangd(): string {
    if (process.env.CLANGD_PATH) return process.env.CLANGD_PATH;
    const storage = process.env.APPDATA ? join(process.env.APPDATA, 'Code/User/globalStorage/llvm-vs-code-extensions.vscode-clangd/install') : '';
    for (const version of existsSync(storage) ? readdirSync(storage).sort().reverse() : []) {
        for (const folder of readdirSync(join(storage, version))) {
            const exe = join(storage, version, folder, 'bin', 'clangd.exe');
            if (existsSync(exe)) return exe;
        }
    }
    throw new Error('clangd 를 찾지 못했습니다. CLANGD_PATH 를 두거나 VS Code 의 clangd 확장으로 받습니다');
}

export interface Diagnostic { severity?: number; message: string; range: { start: { line: number } } }

export class StdioHost implements Host {
    private readonly process: ChildProcessWithoutNullStreams;
    private buffer = Buffer.alloc(0);
    private nextId = 0;
    private readonly pending = new Map<number, (message: { result?: unknown; error?: { message: string } }) => void>();
    private readonly opened = new Set<string>();
    private readonly diagnostics = new Map<string, Diagnostic[]>();
    private indexed: () => void = () => {};
    private readonly indexing: Promise<void>;

    constructor(clangd: string, private readonly root: string) {
        this.process = spawn(clangd, ['--background-index', '--log=error'], { cwd: root });
        this.process.stdout.on('data', (data: Buffer) => this.receive(data));
        this.process.stderr.resume();
        this.indexing = new Promise(resolve => { this.indexed = resolve; });
    }

    uri(file: string): string {
        return normalizeUri(pathToFileURL(join(this.root, file)).href);
    }

    async start(): Promise<void> {
        await this.request('initialize', {
            rootUri: pathToFileURL(this.root).href,
            capabilities: {
                window: { workDoneProgress: true },
                textDocument: { documentSymbol: { hierarchicalDocumentSymbolSupport: true } },
            },
        });
        this.send({ method: 'initialized', params: {} });
    }

    /** 첫 문서를 연 뒤 부른다. 백그라운드 색인이 끝나야 다른 번역 단위의 참조가 나온다. */
    waitForIndex(): Promise<void> {
        return this.indexing;
    }

    /** 띄운 clangd 가 내려갈 때까지 기다린다(Windows 는 그때까지 작업 폴더를 잡고 있다). */
    stop(): Promise<void> {
        if (this.process.exitCode !== null) return Promise.resolve();
        return new Promise(resolve => {
            this.process.once('exit', () => resolve());
            this.process.kill();
        });
    }

    request<T>(method: string, params: unknown): Promise<T> {
        const id = ++this.nextId;
        return new Promise((resolve, reject) => {
            this.pending.set(id, message => (message.error
                ? reject(new Error(`${method} ${JSON.stringify(params)}: ${message.error.message}`))
                : resolve(message.result as T)));
            this.send({ id, method, params });
        });
    }

    async open(uri: string): Promise<string> {
        const key = normalizeUri(uri);
        const text = readFileSync(fileURLToPath(key), 'utf8');
        if (!this.opened.has(key)) {
            this.opened.add(key);
            this.send({ method: 'textDocument/didOpen', params: { textDocument: { uri: key, languageId: 'cpp', version: 1, text } } });
        }
        return text;
    }

    async read(uri: string): Promise<string> {
        return readFileSync(fileURLToPath(normalizeUri(uri)), 'utf8');
    }

    readonly referenceLimit = 1000;

    canonical(uri: string): string {
        return normalizeUri(uri);
    }

    /** 문서를 처음 열고 진단을 받는다. 새로 띄운 clangd 에만 쓴다(같은 글을 다시 보내면 clangd 는 다시 진단하지 않는다). */
    async diagnose(uri: string): Promise<Diagnostic[]> {
        const key = normalizeUri(uri);
        await this.open(key);
        for (let i = 0; i < 600; i++) {
            const found = this.diagnostics.get(key);
            if (found) return found;
            await new Promise(resolve => setTimeout(resolve, 50));
        }
        throw new Error(`진단이 오지 않습니다: ${key}`);
    }

    private send(message: object): void {
        const body = JSON.stringify({ jsonrpc: '2.0', ...message });
        this.process.stdin.write(`Content-Length: ${Buffer.byteLength(body)}\r\n\r\n${body}`);
    }

    private receive(data: Buffer): void {
        this.buffer = Buffer.concat([this.buffer, data]);
        for (;;) {
            const header = this.buffer.indexOf('\r\n\r\n');
            if (header < 0) return;
            const length = Number(/Content-Length: (\d+)/.exec(this.buffer.subarray(0, header).toString())![1]);
            if (this.buffer.length < header + 4 + length) return;
            const message = JSON.parse(this.buffer.subarray(header + 4, header + 4 + length).toString());
            this.buffer = this.buffer.subarray(header + 4 + length);
            if (message.method === 'textDocument/publishDiagnostics') {
                this.diagnostics.set(normalizeUri(message.params.uri), message.params.diagnostics);
            } else if (message.method === '$/progress') {
                if (message.params.token === 'backgroundIndexProgress' && message.params.value.kind === 'end') this.indexed();
            } else if (message.method && message.id !== undefined) {
                this.send({ id: message.id, result: null });
            } else if (message.id !== undefined) {
                this.pending.get(message.id)?.(message);
                this.pending.delete(message.id);
            }
        }
    }
}
