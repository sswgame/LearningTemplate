'use strict';

/**
 * @file CommentFold.js
 * @brief 확장 진입점입니다 — 주석 접기 범위 제공자 · 토글 명령 · 상태 표시줄 단추 · 접힘 상태 기억을 잇습니다.
 * @details 접기 범위는 `FoldingRangeProvider` 로 `FoldingRangeKind.Comment` 를 내고, 접기 · 펼치기는 VS Code 의 `editor.fold` /
 *          `editor.unfold` 에 주석 범위의 시작 줄만 넘깁니다 — 코드 블록의 접힘 상태는 건드리지 않습니다. VS Code 는 여러 제공자
 *          (C/C++ · clangd)의 범위를 합치므로, 같은 줄에서 시작하는 남의 주석 범위가 이겨도 접히는 것은 그 주석입니다.
 *          그런 확장이 없으면 들여쓰기 코드 범위도 함께 냅니다 — 제공자를 등록하면 VS Code 가 들여쓰기 접기를 끄기 때문입니다.
 *          명령 · 설정 · 언어를 적는 곳은 package.json 하나입니다: 명령 `commentFold.<이름>` 은 컨트롤러의 같은 이름 메서드에 걸리고,
 *          설정은 `contributes.configuration` 의 키를 그대로 읽고, 다루는 언어는 `activationEvents` 의 `onLanguage:` 줄입니다.
 *          상용 대조: VS Code 내장 `editor.foldAllBlockComments` 는 블록 주석만 접고 토글 상태가 없다. JetBrains IDE 는 "처음 열 때 접을 것" 을
 *          종류(파일 머리 · 문서 주석)로 고른다 — 이 확장은 `//` 줄 묶음까지 접고 종류별로 토글하며, 토글한 파일은 접은 종류를 기억했다가 그대로 연다.
 */

const vscode = require('vscode');

const { FoldType, scanComments, collectFoldRanges } = require('./CommentScanner');
const { kListFoldType, reconcileFoldedTypes, shouldFoldOnToggle, FoldMemory } = require('./FoldState');
const { collectIndentRanges } = require('./IndentFolding');

const kConfigurationSection = 'commentFold';
/** @brief 활성 편집기가 다루는 언어일 때 참인 문맥 키입니다(package.json 의 `enablement` · 메뉴 `when` 이 쓴다). */
const kSupportedContextKey = 'commentFold.isSupported';
/** @brief 작업 영역 저장소에서 파일별 접힘 기억을 두는 키입니다. */
const kMemoryKey = 'commentFold.foldedTypes';
const kLanguageEventPrefix = 'onLanguage:';
/** @brief C · C++ 코드 접기 범위를 내는 확장입니다. 하나라도 켜져 있으면 들여쓰기 범위를 내지 않습니다(그 확장의 범위가 정확하다). */
const kListCppFoldingExtensionId = ['ms-vscode.cpptools', 'llvm-vs-code-extensions.vscode-clangd'];

/**
 * @brief 이 확장이 코드(들여쓰기) 접기 범위도 내야 하는가.
 * @details 접기 제공자를 등록하면 VS Code 는 그 언어의 들여쓰기 접기를 끈다 — 코드 범위를 내는 다른 확장이 없으면 대신 낸다.
 *          C/C++ 확장은 `C_Cpp.codeFolding` 이 `disabled` 이면 범위를 내지 않는다. HLSL 은 아는 제공자가 없어 늘 낸다.
 */
function needsCodeRangesInternal(document) {
    if (document.languageId === 'hlsl')
        return true;
    const bHasCpptools = vscode.extensions.getExtension(kListCppFoldingExtensionId[0]) !== undefined
        && vscode.workspace.getConfiguration('C_Cpp').get('codeFolding') !== 'disabled';   // 창 범위 설정이라 문서를 주지 않는다(주면 VS Code 가 로그에 경고를 남긴다)
    return !bHasCpptools && vscode.extensions.getExtension(kListCppFoldingExtensionId[1]) === undefined;
}

/**
 * @brief 문서마다 접을 범위 · 설정 · 접힌 종류를 들고, 명령 · 상태 표시줄을 고칩니다. 공개 메서드 가운데 명령과 이름이 같은 것이 그 명령입니다.
 */
class CommentFoldController {
    /**
     * @param packageJson 확장 매니페스트입니다 — 다루는 언어와 설정 이름을 여기서 읽습니다.
     * @param memento 파일별 접힘 기억을 두는 작업 영역 저장소(`ExtensionContext.workspaceState`)입니다.
     */
    constructor(packageJson, memento) {
        /** @brief 다루는 언어입니다(VS Code 언어 id — `.h` · `.hpp` · `.inl` · `.cc` 는 cpp, `.hlsli` 는 hlsl). */
        this._listLanguageId = packageJson.activationEvents.filter((event) => event.startsWith(kLanguageEventPrefix)).map((event) => event.slice(kLanguageEventPrefix.length));
        /** @brief 설정 이름입니다(`commentFold.` 뒤). 기본값 · 형식은 package.json 한 곳에 있습니다. */
        this._listSettingName = packageJson.contributes.configuration.flatMap((section) => Object.keys(section.properties))
            .filter((key) => key.startsWith(`${kConfigurationSection}.`)).map((key) => key.slice(kConfigurationSection.length + 1));
        /** @brief 작업 영역 저장소입니다. */
        this._memento = memento;
        /** @brief 파일별 접힘 기억입니다(세션을 넘는다). */
        this._memory = new FoldMemory(memento.get(kMemoryKey));
        /** @brief 문서 URI → `{ version, listRange, listCodeRange }`. 토크나이즈는 문서 판이 바뀔 때만 합니다. */
        this._mapRange = new Map();
        /** @brief 문서 URI → `{ settings, bNeedsCodeRanges, tabSize }`. 설정 · 확장 목록이 바뀔 때까지 문서마다 한 번 읽습니다. */
        this._mapSetup = new Map();
        /** @brief 문서 URI → 접힌 종류(`Set`). 없으면 모두 펴짐입니다. */
        this._mapFoldedType = new Map();
        /** @brief 이미 연 문서입니다(열 때 접기는 처음 볼 때 한 번만). */
        this._setOpened = new Set();
        /** @brief 문맥 키에 마지막으로 넣은 값입니다. */
        this._bSupportedContext = null;
        /** @brief 접기 범위가 바뀌었다고 VS Code 에 알립니다(설정이 바뀔 때). */
        this._rangeChangeEmitter = new vscode.EventEmitter();
        this.onDidChangeFoldingRanges = this._rangeChangeEmitter.event;
        /** @brief 지금 상태를 보이는 상태 표시줄 단추입니다. 누르면 토글합니다. */
        this._statusItem = vscode.window.createStatusBarItem('commentFold.status', vscode.StatusBarAlignment.Right, 100);
        this._statusItem.name = 'Comment Fold';
        this._statusItem.command = `${kConfigurationSection}.toggle`;
    }

    /** @brief 접기 범위 제공자를 걸 언어 선택자입니다. */
    getLanguageSelector() {
        return this._listLanguageId.map((language) => ({ language }));
    }

    /** @brief 문서가 다루는 언어인가. */
    isSupported(document) {
        return this._listLanguageId.includes(document.languageId);
    }

    /** @brief 문서의 설정 값입니다(package.json 의 `commentFold.*` 키 전부, 이름은 `commentFold.` 뒤). */
    getSettings(document) {
        return this._getSetup(document).settings;
    }

    /** @brief 주석 접을 범위 `[{ start, end, type }]` 입니다. */
    getFoldRanges(document) {
        return this._getRangeEntry(document).listRange;
    }

    /** @brief 문서에서 접혀 있다고 아는 종류(`Set` 의 사본)입니다. */
    getFoldedTypes(document) {
        const uniqueFoldedType = this._mapFoldedType.get(document.uri.toString());
        return new Set(uniqueFoldedType === undefined ? [] : uniqueFoldedType);
    }

    /** @brief `FoldingRangeProvider` 입니다 — 주석 범위와, 필요하면 들여쓰기 코드 범위입니다. */
    provideFoldingRanges(document) {
        const entry = this._getRangeEntry(document);
        return entry.listRange.map((range) => new vscode.FoldingRange(range.start, range.end, vscode.FoldingRangeKind.Comment))
            .concat(entry.listCodeRange.map((range) => new vscode.FoldingRange(range.start, range.end)));
    }

    /** @brief 명령 `Toggle Comments` — 설정 `commentFold.types` 의 종류를 접거나 폅니다. */
    toggle() {
        return this._toggleTypes((document) => this._getTargetTypes(document));
    }

    /** @brief 명령 `Toggle File Header Comments` — 파일 머리 주석만. */
    toggleHeader() {
        return this._toggleTypes(() => [FoldType.Header]);
    }

    /** @brief 명령 `Toggle Documentation Comments` — 문서 주석만. */
    toggleDoc() {
        return this._toggleTypes(() => [FoldType.Doc]);
    }

    /** @brief 명령 `Toggle Plain Comments` — 그 밖의 주석만. */
    togglePlain() {
        return this._toggleTypes(() => [FoldType.Plain]);
    }

    /**
     * @brief 편집기에서 @p listType 종류의 주석을 모두 접거나(bFold) 폅니다. `editor.fold` 는 활성 편집기에 하므로 먼저 활성으로 만듭니다.
     * @details 그 종류의 주석이 문서에 없으면 아무것도 하지 않습니다(없는 것을 "접힘" 으로 적지 않는다).
     * @param bRemember 파일별 기억에 쓸지입니다. 사용자가 토글한 것만 true 입니다 — 열 때 저절로 접은 것을 쓰면 그 뒤의 설정 변경이 그 파일에 듣지 않습니다.
     */
    async setTypesFolded(editor, listType, bFold, bRemember) {
        const listLine = this.getFoldRanges(editor.document).filter((range) => listType.includes(range.type)).map((range) => range.start);
        if (listLine.length === 0)
            return;
        if (vscode.window.activeTextEditor !== editor)
            await vscode.window.showTextDocument(editor.document, editor.viewColumn);
        // levels 1 · direction down: 시작 줄을 품은 가장 안쪽 범위(그 주석) 하나만 — 바깥 코드 블록과 안쪽 범위는 그대로 둔다.
        await vscode.commands.executeCommand(bFold ? 'editor.fold' : 'editor.unfold', { levels: 1, direction: 'down', selectionLines: listLine });
        const uniquePresentType = this._getPresentTypes(editor.document);
        const uniqueFoldedType = this.getFoldedTypes(editor.document);
        for (const type of listType) {
            if (bFold && uniquePresentType.has(type))
                uniqueFoldedType.add(type);
            else
                uniqueFoldedType.delete(type);
        }
        this._setFoldedTypes(editor.document, uniqueFoldedType, bRemember);
    }

    /** @brief 편집기가 활성이 되면: 처음 보는 문서는 기억한 대로(없으면 `foldOnOpen` 대로) 접고, 상태 표시줄을 고칩니다. */
    async handleActiveEditor(editor) {
        this.refreshStatus();
        if (editor === undefined || !this.isSupported(editor.document))
            return;
        const key = editor.document.uri.toString();
        if (this._setOpened.has(key))
            return;
        this._setOpened.add(key);
        const settings = this.getSettings(editor.document);
        const uniqueRememberedType = this._isRemembered(editor.document) ? this._memory.find(key) : undefined;
        let listType = [];
        if (uniqueRememberedType !== undefined)
            listType = Array.from(uniqueRememberedType);
        else if (settings.foldOnOpen)
            listType = this._getTargetTypes(editor.document);
        if (listType.length > 0)
            await this.setTypesFolded(editor, listType, true, false);
    }

    /** @brief 편집기의 보이는 줄이 바뀌면(스크롤 · 손으로 접고 펴기) 아는 상태를 화면에 맞춰 고칩니다. 기억 파일에는 쓰지 않습니다. */
    handleVisibleRanges(editor) {
        if (!this.isSupported(editor.document))
            return;
        const uniqueKnownType = this.getFoldedTypes(editor.document);
        const uniqueSeenType = this._reconcile(editor);
        if (kListFoldType.some((type) => uniqueKnownType.has(type) !== uniqueSeenType.has(type)))
            this._setFoldedTypes(editor.document, uniqueSeenType, false);
    }

    /** @brief 문서를 닫으면 캐시 · 이 창의 상태를 지웁니다(파일별 기억은 남는다). */
    forgetDocument(document) {
        const key = document.uri.toString();
        this._mapRange.delete(key);
        this._mapSetup.delete(key);
        this._mapFoldedType.delete(key);
        this._setOpened.delete(key);
    }

    /** @brief 설정 · 확장 목록이 바뀌면 캐시를 버리고 범위를 다시 받게 합니다. */
    handleConfigurationChange(event) {
        if (!event.affectsConfiguration(kConfigurationSection) && !event.affectsConfiguration('editor.tabSize') && !event.affectsConfiguration('C_Cpp.codeFolding'))
            return;
        this.invalidate();
    }

    /** @brief 문서마다 읽어 둔 설정 · 범위를 버립니다. */
    invalidate() {
        this._mapRange.clear();
        this._mapSetup.clear();
        this._rangeChangeEmitter.fire();
        this.refreshStatus();
    }

    /** @brief 상태 표시줄 단추와 문맥 키를 활성 편집기 상태로 고칩니다. 다루지 않는 언어면 단추를 숨깁니다. */
    refreshStatus() {
        const editor = vscode.window.activeTextEditor;
        const bSupported = editor !== undefined && this.isSupported(editor.document);
        if (this._bSupportedContext !== bSupported) {
            this._bSupportedContext = bSupported;
            void vscode.commands.executeCommand('setContext', kSupportedContextKey, bSupported);
        }
        if (!bSupported) {
            this._statusItem.hide();
            return;
        }
        // 문서에 있는 종류만 견준다 — 문서 주석이 없는 파일에서 "문서 주석이 안 접혔다" 고 하지 않는다.
        const uniquePresentType = this._getPresentTypes(editor.document);
        const uniqueFoldedType = this.getFoldedTypes(editor.document);
        const listFoldedType = kListFoldType.filter((type) => uniqueFoldedType.has(type) && uniquePresentType.has(type));
        const listTargetType = this._getTargetTypes(editor.document).filter((type) => uniquePresentType.has(type));
        const bExactlyTarget = listFoldedType.length === listTargetType.length && listTargetType.every((type) => uniqueFoldedType.has(type));
        if (listFoldedType.length === 0) {
            this._statusItem.text = '$(unfold) Comments';
            this._statusItem.tooltip = 'Comments are expanded - click to fold them';
        } else {
            // 토글 대상과 다르게 접혀 있으면(종류별 명령 · 손으로 접음) 무엇이 접혀 있는지 적는다.
            this._statusItem.text = bExactlyTarget ? '$(fold) Comments' : `$(fold) Comments: ${listFoldedType.join(' · ')}`;
            // 접힌 것이 토글 대상이 아니면 누를 때 펴지지 않는다 — 대상 종류가 접히고, 대상이 문서에 없으면 아무 일도 없다.
            let clickText = ' - click to unfold them';
            if (shouldFoldOnToggle(listTargetType, uniqueFoldedType))
                clickText = listTargetType.length === 0 ? '' : ` - click to fold ${listTargetType.join(', ')} comments`;
            this._statusItem.tooltip = `Folded: ${listFoldedType.join(', ')} comments${clickText}`;
        }
        this._statusItem.show();
    }

    dispose() {
        this._statusItem.dispose();
        this._rangeChangeEmitter.dispose();
    }

    /** @brief 토글 대상 종류입니다 — 설정 `commentFold.types` 에서 아는 종류만, 정해진 순서로. */
    _getTargetTypes(document) {
        const listConfigured = this.getSettings(document).types;
        return kListFoldType.filter((type) => Array.isArray(listConfigured) && listConfigured.includes(type));
    }

    /** @brief 문서에 접을 범위가 있는 종류(`Set`)입니다. */
    _getPresentTypes(document) {
        return new Set(this.getFoldRanges(document).map((range) => range.type));
    }

    /** @brief 활성 편집기에서 종류들을 토글합니다. 방향은 화면으로 바로잡은 상태가 정합니다(`shouldFoldOnToggle`). */
    async _toggleTypes(chooseTypes) {
        const editor = vscode.window.activeTextEditor;
        if (editor === undefined || !this.isSupported(editor.document))
            return;
        const uniquePresentType = this._getPresentTypes(editor.document);
        const listType = chooseTypes(editor.document).filter((type) => uniquePresentType.has(type));
        // `editor.fold` 는 포커스가 있는 코드 편집기에 가고, 채팅 · 디버그 콘솔의 입력 칸도 코드 편집기다 — 활성 편집기로 포커스를 옮긴다.
        // diff 는 옮기면 늘 오른쪽으로 가므로 그대로 둔다. 열 때 저절로 접는 길은 포커스를 뺏지 않는다(탐색기에서 미리 보는 중일 수 있다).
        const activeTab = vscode.window.tabGroups.activeTabGroup.activeTab;
        if (activeTab === undefined || (activeTab.input instanceof vscode.TabInputTextDiff) === false)
            await vscode.commands.executeCommand('workbench.action.focusActiveEditorGroup');
        await this.setTypesFolded(editor, listType, shouldFoldOnToggle(listType, this._reconcile(editor)), true);
    }

    /** @brief 아는 접힘 상태를 편집기에 보이는 줄로 바로잡은 것입니다. */
    _reconcile(editor) {
        const listVisibleRange = editor.visibleRanges.map((range) => ({ start: range.start.line, end: range.end.line }));
        return reconcileFoldedTypes(this.getFoldRanges(editor.document), this.getFoldedTypes(editor.document), listVisibleRange);
    }

    /** @brief 문서의 접힌 종류를 적고 상태 표시줄을 고칩니다. @p bRemember 이고 설정이 켜져 있으면 파일별 기억에도 씁니다. */
    _setFoldedTypes(document, uniqueFoldedType, bRemember) {
        const key = document.uri.toString();
        this._mapFoldedType.set(key, uniqueFoldedType);
        if (bRemember && this._isRemembered(document)) {
            this._memory.remember(key, uniqueFoldedType);
            void this._memento.update(kMemoryKey, this._memory.toJson());
        }
        this.refreshStatus();
    }

    /** @brief 이 문서의 접힘을 파일별 기억에 두는가 — 설정이 켜져 있고 이름이 있는 문서일 때입니다(제목 없는 문서의 이름은 다른 글에 다시 쓰인다). */
    _isRemembered(document) {
        return document.isUntitled === false && this.getSettings(document).rememberState === true;
    }

    /** @brief 문서의 설정과 거기서 나오는 값입니다. 설정 API 는 문서 판마다가 아니라 문서마다 한 번 부릅니다. */
    _getSetup(document) {
        const key = document.uri.toString();
        const cached = this._mapSetup.get(key);
        if (cached !== undefined)
            return cached;
        const configuration = vscode.workspace.getConfiguration(kConfigurationSection, document);
        const settings = {};
        for (const name of this._listSettingName)
            settings[name] = configuration.get(name);
        const bNeedsCodeRanges = needsCodeRangesInternal(document);
        const setup = { settings, bNeedsCodeRanges, tabSize: bNeedsCodeRanges ? vscode.workspace.getConfiguration('editor', document).get('tabSize') : 0 };
        this._mapSetup.set(key, setup);
        return setup;
    }

    /** @brief 문서 판의 범위 캐시 항목입니다. 판이 바뀌었으면 다시 셉니다. */
    _getRangeEntry(document) {
        const key = document.uri.toString();
        const cached = this._mapRange.get(key);
        if (cached !== undefined && cached.version === document.version)
            return cached;
        const setup = this._getSetup(document);
        const text = document.getText();
        const listRange = collectFoldRanges(scanComments(text), setup.settings.minimumLineCount);
        let listCodeRange = [];
        if (setup.bNeedsCodeRanges) {
            // 같은 줄에서 시작하는 범위는 VS Code 가 하나만 남긴다 — 주석 범위가 남게 코드 범위 쪽을 뺀다.
            const setCommentStart = new Set(listRange.map((range) => range.start));
            listCodeRange = collectIndentRanges(text, setup.tabSize).filter((range) => !setCommentStart.has(range.start));
        }
        const entry = { version: document.version, listRange, listCodeRange };
        this._mapRange.set(key, entry);
        return entry;
    }
}

/**
 * @brief package.json 의 명령마다 컨트롤러의 같은 이름 메서드를 겁니다(`commentFold.toggleDoc` → `controller.toggleDoc()`).
 * @details 명령을 더하는 곳은 package.json `contributes.commands` 한 줄과 그 메서드입니다. 메서드가 없으면 켜질 때 던집니다.
 */
function registerCommandInternal(context, controller) {
    for (const contribution of context.extension.packageJSON.contributes.commands.filter(({ command }) => command.startsWith(`${kConfigurationSection}.`))) {
        const commandId = contribution.command;
        const methodName = commandId.slice(commandId.indexOf('.') + 1);
        if (typeof controller[methodName] !== 'function')
            throw new Error(`package.json 의 명령 ${commandId} 를 처리할 CommentFoldController.${methodName}() 가 없습니다`);
        // 편집기 제목 막대는 문서 URI 를 인자로 넘긴다 — 명령은 늘 활성 편집기에 하므로 받지 않는다.
        context.subscriptions.push(vscode.commands.registerCommand(commandId, () => controller[methodName]()));
    }
}

/**
 * @brief VS Code 가 확장을 켤 때 부릅니다.
 * @return 통합 테스트가 쓰는 손잡이(컨트롤러)입니다.
 */
function activate(context) {
    const controller = new CommentFoldController(context.extension.packageJSON, context.workspaceState);
    registerCommandInternal(context, controller);
    context.subscriptions.push(
        controller,
        vscode.languages.registerFoldingRangeProvider(controller.getLanguageSelector(), controller),
        vscode.window.onDidChangeActiveTextEditor((editor) => controller.handleActiveEditor(editor)),
        vscode.window.onDidChangeTextEditorVisibleRanges((event) => controller.handleVisibleRanges(event.textEditor)),
        vscode.workspace.onDidCloseTextDocument((document) => controller.forgetDocument(document)),
        vscode.workspace.onDidChangeConfiguration((event) => controller.handleConfigurationChange(event)),
        vscode.extensions.onDidChange(() => controller.invalidate()),
    );
    controller.handleActiveEditor(vscode.window.activeTextEditor);
    return controller;
}

function deactivate() {}

module.exports = {
    activate,
    deactivate,
};
