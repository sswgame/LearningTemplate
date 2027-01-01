/**
 * @file AssetGuid.ts
 * @brief `guid:` 참조의 호버 · 정의로 이동 · 줄 끝 경로 표시와 에셋 검색 명령을 색인(`AssetIndex`)에 잇습니다.
 * @details 색인은 작업 폴더마다 하나이고(`AssetIndexStore`), `guid:` 가 보이는 문서나 명령이 처음 물을 때 만듭니다(VS Code 시작을 늦추지 않는다).
 *          줄 끝 표시는 inlay hint 가 아니라 decoration 입니다 — inlay hint 는 `editor.inlayHints.maximumLength`(기본 43 자)에서 잘려 긴 경로의 파일 이름이 안 보인다.
 *          API: https://github.com/microsoft/vscode/blob/release/1.85/src/vscode-dts/vscode.d.ts
 */

import * as fs from 'fs';
import * as path from 'path';
import * as vscode from 'vscode';

import { AssetIndex, AssetTarget, findGuidReferences, GuidReference, kReferencePrefix } from '../Common/AssetIndex';
import { AssetIndexEntry, AssetIndexStore, AssetIndexUpdate, getAssetIndexStore } from '../Common/AssetIndexStore';
import { kLayoutTablePath } from '../Common/ContentLayout';
import type { FeatureInfo } from '../Common/Feature';

const kDocumentSelector = { scheme: 'file' } as const;

interface FoundTarget extends AssetTarget { uri: vscode.Uri; bOnDisk: boolean }
interface FoundReference { guid: string; range: vscode.Range; listTarget: FoundTarget[] }
interface AssetPick extends vscode.QuickPickItem { description: string; uri: vscode.Uri }

function makeTargetUri(index: AssetIndex, target: AssetTarget): vscode.Uri {
    return vscode.Uri.file(path.join(index.root, target.path));
}

/** @brief 산출물 표의 줄은 파일이 아직 없어도 정체성이라, 열기 전에 파일이 있는지 본다. */
function isOnDisk(uri: vscode.Uri): Promise<boolean> {
    return fs.promises.access(uri.fsPath).then(() => true, () => false);
}

export class AssetGuid implements vscode.HoverProvider, vscode.DefinitionProvider {
    private readonly _output: vscode.OutputChannel;
    private readonly _decorationType = vscode.window.createTextEditorDecorationType({ after: { margin: '0 0 0 2em' } });
    private readonly _listDisposable: vscode.Disposable[];

    constructor(private readonly _info: FeatureInfo, private readonly _store: AssetIndexStore) {
        this._output = vscode.window.createOutputChannel(_info.displayName);
        this._listDisposable = [
            this._output,
            this._decorationType,
            _store.onDidUpdate((update) => this._handleUpdate(update)),
            vscode.languages.registerHoverProvider(kDocumentSelector, this),
            vscode.languages.registerDefinitionProvider(kDocumentSelector, this),
            vscode.window.onDidChangeVisibleTextEditors(() => this.refreshVisibleEditors()),
            vscode.window.onDidChangeTextEditorVisibleRanges(({ textEditor }) => this.refreshEditor(textEditor)),
            vscode.workspace.onDidChangeTextDocument(({ document }) => {
                for (const editor of vscode.window.visibleTextEditors.filter((visible) => visible.document === document))
                    this.refreshEditor(editor);
            }),
            vscode.workspace.onDidChangeConfiguration((event) => {
                if (event.affectsConfiguration(_info.prefix))
                    this.refreshVisibleEditors();
            }),
        ];
        this.refreshVisibleEditors();
    }

    dispose(): void {
        this._listDisposable.forEach((disposable) => disposable.dispose());
    }

    /** @brief 문서의 저장소 색인입니다. 색인할 저장소가 아니면 null 입니다. */
    private _findEntry(document: vscode.TextDocument): AssetIndexEntry | null {
        return this._store.getEntry(vscode.workspace.getWorkspaceFolder(document.uri));
    }

    /** @brief 커서 자리의 참조와 그것이 가리키는 에셋들입니다. 참조가 없거나 색인할 저장소가 아니면 null 입니다. */
    async resolveAt(document: vscode.TextDocument, position: vscode.Position): Promise<FoundReference | null> {
        const reference: GuidReference | undefined = findGuidReferences(document.lineAt(position.line).text).find(({ start, end }) => start <= position.character && position.character <= end);
        const entry = reference === undefined ? null : this._findEntry(document);
        if (reference === undefined || entry === null)
            return null;
        const index = await entry.ready;
        const listTarget = await Promise.all(index.find(reference.guid).map(async (target) => {
            const uri = makeTargetUri(index, target);
            return { ...target, uri, bOnDisk: await isOnDisk(uri) };
        }));
        return { guid: reference.guid, range: new vscode.Range(position.line, reference.start, position.line, reference.end), listTarget };
    }

    async provideHover(document: vscode.TextDocument, position: vscode.Position): Promise<vscode.Hover | null> {
        const resolved = await this.resolveAt(document, position);
        if (resolved === null)
            return null;
        const { guid, range, listTarget } = resolved;
        if (listTarget.length === 0)
            return new vscode.Hover(new vscode.MarkdownString(`**모르는 GUID** — 이 작업 폴더의 어느 \`.meta\` 에도 \`${guid}\` 가 없습니다.`), range);
        const listContent = listTarget.map((target) => {
            const markdown = new vscode.MarkdownString(`**${target.domain}** : `);
            if (target.bOnDisk)
                markdown.appendMarkdown('[').appendText(target.relative).appendMarkdown(`](${target.uri.toString()})`);
            else
                markdown.appendText(target.relative).appendMarkdown(' *(디스크에 없음)*');
            if (target.sourcePath !== null)
                markdown.appendMarkdown('\n\n임포트 원본: ').appendText(target.sourcePath);
            return markdown;
        });
        if (listTarget.length > 1)
            listContent.unshift(new vscode.MarkdownString(`**겹친 GUID** — 에셋 ${listTarget.length} 개가 씁니다.`));
        return new vscode.Hover(listContent, range);
    }

    async provideDefinition(document: vscode.TextDocument, position: vscode.Position): Promise<vscode.DefinitionLink[] | null> {
        const resolved = await this.resolveAt(document, position);
        if (resolved === null)
            return null;
        return resolved.listTarget.filter((target) => target.bOnDisk)
            .map((target) => ({ originSelectionRange: resolved.range, targetUri: target.uri, targetRange: new vscode.Range(0, 0, 0, 0) }));
    }

    /** @brief 편집기에 보이는 줄의 끝에 붙일 글입니다. 색인을 아직 읽는 중이면 빈 배열이고, 다 읽으면 다시 그립니다. */
    collectLineLabels(editor: vscode.TextEditor): { line: number; text: string }[] {
        const { document } = editor;
        if (document.uri.scheme !== kDocumentSelector.scheme || !vscode.workspace.getConfiguration(this._info.prefix, document).get('showPaths'))
            return [];
        const listLabel: { line: number; text: string }[] = [];
        for (const range of editor.visibleRanges) {
            for (let line = range.start.line; line <= Math.min(range.end.line, document.lineCount - 1); ++line) {
                const listReference = findGuidReferences(document.lineAt(line).text);
                if (listReference.length === 0)
                    continue;
                const index = this._findEntry(document)?.index ?? null;
                if (index === null)
                    return [];
                listLabel.push({ line, text: listReference.map(({ guid }) => index.find(guid).map((target) => target.id).join(' = ') || '모르는 GUID').join('  |  ') });
            }
        }
        return listLabel;
    }

    refreshEditor(editor: vscode.TextEditor): void {
        editor.setDecorations(this._decorationType, this.collectLineLabels(editor).map(({ line, text }) => ({
            range: editor.document.lineAt(line).range.with({ start: editor.document.lineAt(line).range.end }),
            renderOptions: { after: { contentText: text, color: new vscode.ThemeColor('editorCodeLens.foreground') } },
        })));
    }

    refreshVisibleEditors(): void {
        for (const editor of vscode.window.visibleTextEditors)
            this.refreshEditor(editor);
    }

    /** @brief 에셋을 고르는 창입니다. 고르면 열고, 줄의 단추는 `guid:` 참조를 복사합니다. 통합 테스트가 쓰도록 창을 돌려줍니다. */
    async search(): Promise<vscode.QuickPick<AssetPick> | undefined> {
        const listEntry = (vscode.workspace.workspaceFolders ?? []).map((folder) => this._store.getEntry(folder)).filter((entry) => entry !== null);
        if (listEntry.length === 0)
            throw new Error(`${kLayoutTablePath} 가 있는 작업 폴더가 없습니다`);
        const picker = vscode.window.createQuickPick<AssetPick>();
        picker.placeholder = '경로나 GUID 를 칩니다 — Enter 는 에셋을 열고, 복사 단추는 guid: 참조를 복사합니다';
        picker.matchOnDescription = true;
        picker.busy = true;
        picker.onDidHide(() => picker.dispose());
        picker.onDidTriggerItemButton(async ({ item }) => {
            await vscode.env.clipboard.writeText(item.description);
            picker.hide();
        });
        picker.onDidAccept(async () => {
            const [item] = picker.selectedItems;
            if (item === undefined)
                return;
            picker.hide();
            if (await isOnDisk(item.uri))
                await vscode.commands.executeCommand('vscode.open', item.uri);
            else
                void vscode.window.showWarningMessage(`${this._info.displayName}: ${item.label} 이(가) 디스크에 없습니다.`);
        });
        picker.show();
        const copyButton = { iconPath: new vscode.ThemeIcon('copy'), tooltip: 'guid: 참조 복사' };
        try {
            const listIndex = await Promise.all(listEntry.map((entry) => entry.ready));
            picker.items = listIndex.flatMap((index) => index.getTargets().map((target) => ({
                label: target.id, description: kReferencePrefix + target.guid, uri: makeTargetUri(index, target), buttons: [copyButton],
            })));
            picker.busy = false;
        } catch {
            picker.hide();   // 까닭은 `_handleUpdate` 가 알린다
        }
        return picker;
    }

    private _handleUpdate({ folder, entry, error }: AssetIndexUpdate): void {
        if (error !== undefined) {
            this._output.appendLine(`${folder.name}: 색인 실패 - ${error.stack ?? error.message}`);
            void vscode.window.showErrorMessage(`${this._info.displayName}: ${folder.name} 을(를) 색인하지 못했습니다 — ${error.message}`);
            return;
        }
        const index = entry?.index ?? null;
        if (index !== null) {
            const { guidCount, duplicateCount } = index.getCounts();
            this._output.appendLine([`${folder.name}: GUID ${guidCount}, 중복 ${duplicateCount}`, ...index.getProblems()].join('\n  '));
        }
        this.refreshVisibleEditors();
    }
}

export function activate(context: vscode.ExtensionContext, info: FeatureInfo): AssetGuid {
    return new AssetGuid(info, getAssetIndexStore(context));
}
