'use strict';

/**
 * @file Extension.js
 * @brief 확장 진입점입니다 — `guid:` 참조의 호버 · 정의로 이동 · 줄 끝 경로 표시와 에셋 검색 명령을 색인(`AssetIndex`)에 잇습니다.
 * @details 색인은 작업 폴더마다 하나이고, `guid:` 가 보이는 문서나 명령이 처음 물을 때 만듭니다(VS Code 시작을 늦추지 않는다).
 *          줄 끝 표시는 inlay hint 가 아니라 decoration 입니다 — inlay hint 는 `editor.inlayHints.maximumLength`(기본 43 자)에서 잘려 긴 경로의 파일 이름이 안 보인다.
 *          API: https://github.com/microsoft/vscode/blob/release/1.85/src/vscode-dts/vscode.d.ts
 */

const fs = require('fs');
const path = require('path');
const vscode = require('vscode');

const { AssetIndex } = require('vscode-shared/Source/AssetIndex');
const { kLayoutTablePath, kIdentityTablePath } = require('vscode-shared/Source/ContentLayout');
const { kReferencePrefix, findGuidReferences } = require('vscode-shared/Source/GuidReference');

const kConfigurationSection = 'assetGuid';
const kDocumentSelector = Object.freeze({ scheme: 'file' });
/** @brief 파일 이벤트를 모으는 시간입니다. 체크아웃 · 임포트는 이벤트를 수천 개 냅니다. */
const kUpdateDelayMs = 200;

/** @brief 작업 폴더 하나의 색인과 그 파일 감시입니다. */
class IndexEntry {
    /** @param onDidUpdate 색인이 준비되거나 바뀔 때마다 부릅니다. */
    constructor(folder, onDidUpdate) {
        this.folder = folder;
        /** @brief 다 읽은 색인입니다. 읽는 중이거나 실패했으면 null 입니다. */
        this.index = null;
        this._onDidUpdate = onDidUpdate;
        this._watcher = null;
        this._timer = null;
        this._uniqueChangedPath = new Set();
        this._bDisposed = false;
        /** @brief 색인 작업의 사슬입니다. 기다리면 색인을 주고, 첫 읽기가 실패했으면 던집니다. */
        this.ready = this._load();
    }

    dispose() {
        this._bDisposed = true;
        clearTimeout(this._timer);
        if (this._watcher !== null)
            this._watcher.dispose();
    }

    async _load() {
        const index = await AssetIndex.open(this.folder.uri.fsPath);
        if (!this._bDisposed)
            this._watch(index);   // 읽기보다 먼저 건다 — 읽는 동안 바뀐 파일을 놓치지 않는다
        await index.scan();
        this.index = index;
        return index;
    }

    _watch(index) {
        // 폴더를 지우거나 옮기면 폴더 하나만 알리기도 해 `*.meta` 만 보지 않는다.
        this._watcher = vscode.workspace.createFileSystemWatcher(new vscode.RelativePattern(this.folder, `${index.layout.contentFolder}/**`));
        const enqueue = (uri) => {
            this._uniqueChangedPath.add(path.relative(index.root, uri.fsPath).split(path.sep).join('/'));
            if (this._timer === null)   // 이벤트마다 미루면 긴 임포트가 끝날 때까지 갱신되지 않는다
                this._timer = setTimeout(() => this._flush(index), kUpdateDelayMs);
        };
        this._watcher.onDidCreate(enqueue);
        this._watcher.onDidDelete(enqueue);
        this._watcher.onDidChange((uri) => {
            if (uri.path.endsWith('.meta'))
                enqueue(uri);
        });
    }

    _flush(index) {
        this._timer = null;
        const listPath = Array.from(this._uniqueChangedPath);
        this._uniqueChangedPath.clear();
        this.ready = this.ready.then(async () => {
            await index.update(listPath);
            return index;
        });
        this.ready.then(() => this._onDidUpdate(this), (error) => this._onDidUpdate(this, error));
    }
}

class AssetGuidController {
    constructor() {
        /** @brief 작업 폴더 URI → `IndexEntry` 입니다. */
        this._mapEntry = new Map();
        this._output = vscode.window.createOutputChannel('Asset GUID');
        this._decorationType = vscode.window.createTextEditorDecorationType({ after: { margin: '0 0 0 2em' } });
        // 표가 바뀌면 색인을 버리고 다시 만든다(없거나 틀려서 실패한 색인도 이 길로 되살아난다).
        this._tableWatcher = vscode.workspace.createFileSystemWatcher(`**/{${kLayoutTablePath},${kIdentityTablePath}}`);
        for (const event of [this._tableWatcher.onDidCreate, this._tableWatcher.onDidChange, this._tableWatcher.onDidDelete])
            event((uri) => this._dropEntry(vscode.workspace.getWorkspaceFolder(uri)));
    }

    dispose() {
        for (const entry of this._mapEntry.values())
            entry.dispose();
        this._mapEntry.clear();
        this._tableWatcher.dispose();
        this._decorationType.dispose();
        this._output.dispose();
    }

    /** @brief 작업 폴더의 색인입니다(없으면 만들기 시작한다). 콘텐츠 배치 표가 없는 폴더 · 작업 폴더 밖이면 null 입니다. */
    getEntry(folder) {
        if (folder === undefined || folder.uri.scheme !== 'file')
            return null;
        const key = folder.uri.toString();
        if (!this._mapEntry.has(key)) {
            if (!fs.existsSync(path.join(folder.uri.fsPath, kLayoutTablePath)))
                return null;
            const entry = new IndexEntry(folder, (updated, error) => this._handleUpdate(updated, error));
            this._mapEntry.set(key, entry);
            entry.ready.then(() => this._handleUpdate(entry), (error) => this._handleUpdate(entry, error));
        }
        return this._mapEntry.get(key);
    }

    /** @brief 커서 자리의 참조와 그것이 가리키는 에셋들입니다. 참조가 없거나 색인할 저장소가 아니면 null 입니다. */
    async resolveAt(document, position) {
        const reference = findGuidReferences(document.lineAt(position.line).text).find(({ start, end }) => start <= position.character && position.character <= end);
        const entry = reference === undefined ? null : this.getEntry(vscode.workspace.getWorkspaceFolder(document.uri));
        if (entry === null)
            return null;
        const index = await entry.ready;
        const listTarget = await Promise.all(index.find(reference.guid).map(async (target) => {
            const uri = makeTargetUri(index, target);
            return { ...target, uri, bOnDisk: await isOnDisk(uri) };
        }));
        return { guid: reference.guid, range: new vscode.Range(position.line, reference.start, position.line, reference.end), listTarget };
    }

    async provideHover(document, position) {
        const resolved = await this.resolveAt(document, position);
        if (resolved === null)
            return null;
        const { guid, range, listTarget } = resolved;
        if (listTarget.length === 0)
            return new vscode.Hover(new vscode.MarkdownString(`**Unknown GUID** - no \`.meta\` file in this workspace folder has \`${guid}\`.`), range);
        const listContent = listTarget.map((target) => {
            const markdown = new vscode.MarkdownString(`**${target.domain}** : `);
            if (target.bOnDisk)
                markdown.appendMarkdown('[').appendText(target.relative).appendMarkdown(`](${target.uri.toString()})`);
            else
                markdown.appendText(target.relative).appendMarkdown(' *(not on disk)*');
            if (target.sourcePath !== null)
                markdown.appendMarkdown('\n\nImported from ').appendText(target.sourcePath);
            return markdown;
        });
        if (listTarget.length > 1)
            listContent.unshift(new vscode.MarkdownString(`**Duplicate GUID** - ${listTarget.length} assets have it.`));
        return new vscode.Hover(listContent, range);
    }

    async provideDefinition(document, position) {
        const resolved = await this.resolveAt(document, position);
        if (resolved === null)
            return null;
        return resolved.listTarget.filter((target) => target.bOnDisk)
            .map((target) => ({ originSelectionRange: resolved.range, targetUri: target.uri, targetRange: new vscode.Range(0, 0, 0, 0) }));
    }

    /** @brief 편집기에 보이는 줄의 끝에 붙일 글 `[{ line, text }]` 입니다. 색인을 아직 읽는 중이면 빈 배열이고, 다 읽으면 다시 그립니다. */
    collectLineLabels(editor) {
        const { document } = editor;
        if (document.uri.scheme !== kDocumentSelector.scheme || !vscode.workspace.getConfiguration(kConfigurationSection, document).get('showPaths'))
            return [];
        const listLabel = [];
        for (const range of editor.visibleRanges) {
            for (let line = range.start.line; line <= Math.min(range.end.line, document.lineCount - 1); ++line) {
                const listReference = findGuidReferences(document.lineAt(line).text);
                if (listReference.length === 0)
                    continue;
                const entry = this.getEntry(vscode.workspace.getWorkspaceFolder(document.uri));
                if (entry === null || entry.index === null)
                    return [];
                listLabel.push({ line, text: listReference.map(({ guid }) => entry.index.find(guid).map((target) => target.id).join(' = ') || 'unknown GUID').join('  |  ') });
            }
        }
        return listLabel;
    }

    refreshEditor(editor) {
        editor.setDecorations(this._decorationType, this.collectLineLabels(editor).map(({ line, text }) => ({
            range: editor.document.lineAt(line).range.with({ start: editor.document.lineAt(line).range.end }),
            renderOptions: { after: { contentText: text, color: new vscode.ThemeColor('editorCodeLens.foreground') } },
        })));
    }

    refreshVisibleEditors() {
        for (const editor of vscode.window.visibleTextEditors)
            this.refreshEditor(editor);
    }

    /** @brief 명령 `Search Assets by GUID or Path` — 고르면 열고, 줄의 단추는 `guid:` 참조를 복사합니다. 통합 테스트가 쓰도록 고르는 창을 돌려줍니다. */
    async search() {
        const listEntry = (vscode.workspace.workspaceFolders || []).map((folder) => this.getEntry(folder)).filter((entry) => entry !== null);
        if (listEntry.length === 0) {
            void vscode.window.showWarningMessage(`Asset GUID: no workspace folder has ${kLayoutTablePath}.`);
            return undefined;
        }
        const picker = vscode.window.createQuickPick();
        picker.placeholder = 'Type a path or a GUID - Enter opens the asset, the copy button copies its guid: reference';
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
                void vscode.window.showWarningMessage(`Asset GUID: ${item.label} is not on disk.`);
        });
        picker.show();
        const copyButton = { iconPath: new vscode.ThemeIcon('copy'), tooltip: 'Copy guid: reference' };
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

    _dropEntry(folder) {
        const key = folder === undefined ? '' : folder.uri.toString();
        if (this._mapEntry.has(key)) {
            this._mapEntry.get(key).dispose();
            this._mapEntry.delete(key);
        }
        this.refreshVisibleEditors();
    }

    _handleUpdate(entry, error) {
        if (this._mapEntry.get(entry.folder.uri.toString()) !== entry)
            return;   // 표가 바뀌어 버린 색인이다
        if (error !== undefined) {
            this._output.appendLine(`${entry.folder.name}: 색인 실패 - ${error.stack || error}`);
            void vscode.window.showErrorMessage(`Asset GUID: could not index ${entry.folder.name} - ${error.message}`);
            return;
        }
        const { guidCount, duplicateCount } = entry.index.getCounts();
        this._output.appendLine([`${entry.folder.name}: GUID ${guidCount}, 중복 ${duplicateCount}`, ...entry.index.getProblems()].join('\n  '));
        this.refreshVisibleEditors();
    }
}

function makeTargetUri(index, target) {
    return vscode.Uri.file(path.join(index.root, target.path));
}

/** @brief 산출물 표의 줄은 파일이 아직 없어도 정체성이라, 열기 전에 파일이 있는지 본다. */
async function isOnDisk(uri) {
    return fs.promises.access(uri.fsPath).then(() => true, () => false);
}

/**
 * @brief VS Code 가 확장을 켤 때 부릅니다.
 * @return 통합 테스트가 쓰는 손잡이(컨트롤러)입니다.
 */
function activate(context) {
    const controller = new AssetGuidController();
    context.subscriptions.push(
        controller,
        vscode.commands.registerCommand('assetGuid.search', () => controller.search()),
        vscode.languages.registerHoverProvider(kDocumentSelector, controller),
        vscode.languages.registerDefinitionProvider(kDocumentSelector, controller),
        vscode.window.onDidChangeVisibleTextEditors(() => controller.refreshVisibleEditors()),
        vscode.window.onDidChangeTextEditorVisibleRanges(({ textEditor }) => controller.refreshEditor(textEditor)),
        vscode.workspace.onDidChangeTextDocument(({ document }) => {
            for (const editor of vscode.window.visibleTextEditors.filter((visible) => visible.document === document))
                controller.refreshEditor(editor);
        }),
        vscode.workspace.onDidChangeConfiguration((event) => {
            if (event.affectsConfiguration(kConfigurationSection))
                controller.refreshVisibleEditors();
        }),
    );
    controller.refreshVisibleEditors();
    return controller;
}

function deactivate() {}

module.exports = {
    activate,
    deactivate,
};
