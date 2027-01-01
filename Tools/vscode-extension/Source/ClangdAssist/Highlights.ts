// 고정한 사용처 강조를 편집기에 그리고, 글이 바뀌면 자리를 옮긴 뒤 clangd 에 다시 물어 맞춘다.
import * as vscode from 'vscode';
import { Mark, PinBoard } from './Pins';
import type { Position } from '../Common/CppText';

/** 색 칸. 밝은 · 어두운 테마 모두에서 글자가 읽히도록 옅은 배경만 쓴다 */
const kListColor = ['255, 196, 0', '0, 188, 212', '233, 30, 99', '139, 195, 74', '156, 39, 176', '255, 112, 67'];

/** 글을 고친 뒤 다시 묻기까지 기다리는 시간. 타자 중에는 묻지 않는다 */
const kRefreshDelayMs = 300;

export class Highlights implements vscode.Disposable {
    private readonly boards = new Map<string, PinBoard>();
    private readonly timers = new Map<string, ReturnType<typeof setTimeout>>();
    private readonly subscriptions: vscode.Disposable[] = [];
    /** 칸마다 읽기 · 쓰기 꾸밈. 쓰는 곳은 테두리를 둘러 구분한다 */
    private readonly types = kListColor.map(rgb => {
        const base: vscode.DecorationRenderOptions = {
            backgroundColor: `rgba(${rgb}, 0.3)`, borderRadius: '2px',
            overviewRulerColor: `rgba(${rgb}, 0.8)`, overviewRulerLane: vscode.OverviewRulerLane.Center,
            rangeBehavior: vscode.DecorationRangeBehavior.ClosedClosed,
        };
        return {
            read: vscode.window.createTextEditorDecorationType(base),
            write: vscode.window.createTextEditorDecorationType({ ...base, border: `1px solid rgba(${rgb}, 0.9)` }),
        };
    });

    constructor(private readonly marksAt: (uri: string, position: Position) => Promise<Mark[]>) {
        this.subscriptions.push(
            vscode.workspace.onDidChangeTextDocument(event => this.changed(event)),
            vscode.window.onDidChangeVisibleTextEditors(() => { for (const uri of this.boards.keys()) this.show(uri); }),
            vscode.workspace.onDidCloseTextDocument(document => this.forget(document.uri.toString())),
        );
    }

    board(uri: string): PinBoard {
        let board = this.boards.get(uri);
        if (!board) this.boards.set(uri, board = new PinBoard(kListColor.length));
        return board;
    }

    show(uri: string): void {
        const pins = this.boards.get(uri)?.all ?? [];
        const rangeOf = (mark: Mark): vscode.Range =>
            new vscode.Range(mark.range.start.line, mark.range.start.character, mark.range.end.line, mark.range.end.character);
        for (const editor of vscode.window.visibleTextEditors) {
            if (editor.document.uri.toString() !== uri) continue;
            for (const [color, type] of this.types.entries()) {
                const marks = pins.find(pin => pin.color === color)?.marks ?? [];
                editor.setDecorations(type.read, marks.filter(m => !m.write).map(rangeOf));
                editor.setDecorations(type.write, marks.filter(m => m.write).map(rangeOf));
            }
        }
    }

    private changed(event: vscode.TextDocumentChangeEvent): void {
        const uri = event.document.uri.toString();
        const board = this.boards.get(uri);
        if (!board || board.all.length === 0 || event.contentChanges.length === 0) return;
        // 미확인: 한 사건의 변경들이 고치기 전 좌표라고 보고 뒤에서부터 적용한다(vscode.d.ts 는 순서를 적지 않는다).
        // 어긋나도 아래에서 clangd 에 다시 물어 맞춘다
        const changes = [...event.contentChanges].sort((a, b) => b.range.start.compareTo(a.range.start));
        for (const change of changes) board.shift({ range: change.range, text: change.text });
        clearTimeout(this.timers.get(uri));
        const version = event.document.version;
        this.timers.set(uri, setTimeout(() => void this.refresh(event.document, version), kRefreshDelayMs));
    }

    private async refresh(document: vscode.TextDocument, version: number): Promise<void> {
        const uri = document.uri.toString();
        const board = this.boards.get(uri);
        if (!board) return;
        for (const pin of [...board.all]) {
            const marks = await this.marksAt(uri, pin.anchor).catch(() => undefined);
            // 그 사이에 또 고쳤으면 새 타이머가 다시 묻는다. 실패(clangd 재시작)면 옮겨 둔 자리를 그대로 둔다
            if (document.version !== version) return;
            if (marks) board.refresh(pin, marks);
        }
        this.show(uri);
    }

    private forget(uri: string): void {
        clearTimeout(this.timers.get(uri));
        this.timers.delete(uri);
        this.boards.delete(uri);
    }

    dispose(): void {
        for (const timer of this.timers.values()) clearTimeout(timer);
        for (const subscription of this.subscriptions) subscription.dispose();
        for (const type of this.types) {
            type.read.dispose();
            type.write.dispose();
        }
    }
}
