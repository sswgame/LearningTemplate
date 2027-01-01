'use strict';

/**
 * @file LaunchArgumentController.js
 * @brief 카탈로그 · 선택 · CMake Tools 설정 · 상태 파일을 한자리에서 맞춥니다. 웹뷰는 의도만 보내고 화면 상태만 받습니다.
 * @details 흐름은 한 방향입니다.
 *          1. 웹뷰가 의도(`setGlobalVariable` …)를 보내면 선택을 고치고(`SelectionEdit`) 바로 화면 상태를 다시 보냅니다(미리보기는 즉시).
 *             웹뷰의 단추(실행 · 디버그 · 복사 …)는 package.json 의 명령을 부르고, 명령은 이 클래스의 같은 이름 메서드입니다.
 *          2. 디스크 쓰기는 `kWriteDelayMs` 동안 모았다가 한 번 합니다: `cmake.debugConfig`(켜진 것) · 상태 파일(꺼진 값 · 프리셋).
 *          3. 설정이 밖에서 바뀌면(손으로 고침 · git pull) 그 명령줄을 원본으로 읽어 들입니다. 자기가 쓴 메아리는 서명으로 거릅니다.
 *          4. 소스가 바뀌면 그 파일만 다시 읽어 카탈로그를 고칩니다. 무엇을 읽을지는 설정 `launchArgs.catalog` 의 프로필이 정하고,
 *             프로필이 바뀌면 처음부터 다시 읽습니다(감시도 프로필의 glob 으로 다시 건다).
 */

const vscode = require('vscode');

const CatalogProfile = require('./CatalogProfile');
const { CatalogScanner } = require('./CatalogScanner');
const LaunchArgumentUtil = require('./LaunchArgumentUtil');
const SelectionEdit = require('./SelectionEdit');
const { SelectionStore } = require('./SelectionStore');
const { BuildContextProvider, kCmakeToolsExtensionId } = require('./BuildContextProvider');
const { DebugConfigWriter } = require('./DebugConfigWriter');
const { TargetRunner } = require('./TargetRunner');

/** @brief 마지막 변경 뒤 디스크에 쓰기까지 기다리는 시간입니다. 글을 치는 동안 설정 파일을 매 글자 다시 쓰지 않게 합니다. */
const kWriteDelayMs = 250;
/** @brief 소스 변경을 모았다가 다시 읽기까지 기다리는 시간입니다(저장 한 번에 여러 이벤트가 온다). */
const kRescanDelayMs = 400;
const kDeleteActionLabel = '지우기';
/** @brief 선택을 고치지 않는 하나뿐인 웹뷰 의도입니다: 항목이 정의된 소스 줄 열기. */
const kOpenLocationIntent = 'openLocation';
/** @brief 프로필 설정 이름입니다(package.json `contributes.configuration`). */
const kProfileSection = 'launchArgs';
const kProfileKey = 'catalog';

/** @brief 설정에 쓰는 두 칸의 서명입니다. 같으면 같은 내용입니다. */
function makeSignatureInternal(listArgument, listEnvironment) {
    return JSON.stringify({ argument: listArgument, environment: listEnvironment });
}

/** @brief 맵을 웹뷰로 보낼 수 있는 객체로 바꿉니다. */
function makeObjectFromMapInternal(map) {
    const result = {};
    for (const [key, value] of map)
        result[key] = { ...value };
    return result;
}

/**
 * @brief 확장 하나에 하나입니다. 웹뷰 공급자와 명령이 이것을 부릅니다.
 */
class LaunchArgumentController {
    /**
     * @param workspaceFolder 엔진 저장소 작업 폴더입니다.
     * @param logger `LogOutputChannel` 입니다.
     * @param scanCache 소스 스캔 결과를 두는 `ScanCache` 입니다. null 이면 시작할 때마다 모든 소스를 읽습니다.
     */
    constructor(workspaceFolder, logger, scanCache) {
        /** @brief 엔진 저장소 작업 폴더입니다. */
        this._workspaceFolder = workspaceFolder;
        /** @brief 출력 채널입니다. */
        this._logger = logger;
        /** @brief 소스 스캔 결과 캐시입니다. 없으면 null 입니다. */
        this._scanCache = scanCache;
        /** @brief 지금 프로필입니다. 없으면 빈 프로필(카탈로그 없음)입니다. */
        this._profile = CatalogProfile.makeEmptyProfile();
        /** @brief 프로필 출처(`settings` · 파일 경로 · 빈 글)입니다. */
        this._profileSource = '';
        /** @brief 프로필을 읽다 생긴 문제입니다. */
        this._listProfileProblem = [];
        /** @brief 소스 → 카탈로그입니다. 프로필이 바뀌면 새로 만듭니다. */
        this._scanner = new CatalogScanner(workspaceFolder.uri.fsPath, this._profile);
        /** @brief 프로필 glob 으로 건 파일 감시입니다. */
        this._listWatcherDisposable = [];
        /** @brief 상태 파일입니다. */
        this._store = new SelectionStore(workspaceFolder.uri.fsPath);
        /** @brief `cmake.debugConfig` 입니다. */
        this._writer = new DebugConfigWriter(workspaceFolder);
        /** @brief CMake Tools 빌드 문맥입니다. */
        this._buildContext = new BuildContextProvider(workspaceFolder, logger);
        /** @brief 실행 · 디버그입니다. */
        this._runner = new TargetRunner(workspaceFolder, logger);
        /** @brief 지금 카탈로그입니다. */
        this._catalog = { listGlobalVariable: [], listArgument: [], listExclusiveGroup: [], listProblem: [] };
        /** @brief 카탈로그가 바뀔 때마다 오르는 번호입니다. 웹뷰가 행을 다시 만들지 정합니다. */
        this._catalogVersion = 0;
        /** @brief 지금 선택입니다. */
        this._selection = LaunchArgumentUtil.makeEmptySelection();
        /** @brief 진행 중이거나 끝난 초기화입니다. 시작 전이거나 졌으면 null 이고, 다음 `whenInitialized` 가 다시 시작합니다. */
        this._initialization = null;
        /** @brief 마지막 초기화 실패입니다(빈 글이면 없음). */
        this._initializationError = '';
        /** @brief 첫 스캔 · 설정 읽기가 끝났는지입니다. */
        this._bInitialized = false;
        /** @brief 상태 파일을 읽다 생긴 문제입니다(빈 글이면 없음). */
        this._storeProblem = '';
        /** @brief 마지막 설정 쓰기 실패입니다(빈 글이면 없음). */
        this._writeError = '';
        /** @brief 설정에 마지막으로 쓴(또는 읽어 맞춘) 내용의 서명입니다. 자기 쓰기의 메아리를 거릅니다. */
        this._lastWrittenSignature = '';
        /** @brief 미뤄 둔 디스크 쓰기 타이머입니다. */
        this._writeTimer = null;
        /** @brief 쓰기를 차례로 세우는 약속 사슬입니다(겹쳐 쓰지 않게). */
        this._writeChain = Promise.resolve();
        /** @brief 카탈로그를 바꾸는 일(초기화 · 다시 읽기)을 차례로 세우는 약속 사슬입니다. 스캔이 겹치면 늦게 끝난 옛 결과가 새 것을 덮습니다. */
        this._catalogChain = Promise.resolve();
        /** @brief 다시 읽을 소스 경로입니다. */
        this._uniquePendingRescanPath = new Set();
        /** @brief 미뤄 둔 다시 읽기 타이머입니다. */
        this._rescanTimer = null;
        /** @brief 구독입니다. */
        this._listDisposable = [];
        /** @brief 화면 상태가 바뀌면 알리는 이벤트입니다. */
        this._viewEmitter = new vscode.EventEmitter();
        /** @brief 화면 상태가 바뀐 뒤 부르는 이벤트입니다. */
        this.onDidChangeView = this._viewEmitter.event;
    }

    /**
     * @brief 상태 파일 → 소스 스캔 → 설정 읽기 순으로 첫 상태를 만들고, 이어서 CMake Tools 문맥을 읽습니다.
     * @return 둘 다 끝나면 풀리는 약속입니다. 화면 · 명령은 앞의 것(`whenInitialized`)만 기다립니다.
     */
    async initialize() {
        try {
            await this.whenInitialized();
        } finally {
            await this._buildContext.initialize();   // 첫 스캔이 져도 구독해 둔다 — 초기화는 다음 명령이 다시 한다
        }
    }

    /**
     * @brief 첫 스캔 · 설정 읽기가 끝나면 풀립니다. 아직 시작하지 않았거나 앞의 초기화가 졌으면 새로 시작하고, 지면 그 오류로 거절합니다.
     * @details 명령(실행 · 디버그 · 복사 · 다시 읽기)은 이것을 기다린 뒤에 돕니다 — 빈 선택으로 `cmake.debugConfig` 를 덮어쓰지 않게 합니다.
     */
    whenInitialized() {
        if (this._initialization === null) {
            this._initialization = this._runCatalogWork(() => this._initializeNow());
            this._initialization.catch((error) => {
                this._initialization = null;
                this._initializationError = error.message;
                this._notifyView();
            });
        }
        return this._initialization;
    }

    /** @brief 카탈로그를 바꾸는 일을 앞의 일이 끝난 뒤에 돌립니다. @p work 안에서 다시 부르면 서로 기다려 멈춥니다. */
    _runCatalogWork(work) {
        this._catalogChain = this._catalogChain.then(work, work);
        return this._catalogChain;
    }

    /** @brief 초기화 본체입니다. `whenInitialized` 만 부릅니다. */
    async _initializeNow() {
        this._storeProblem = await this._store.load();
        if (this._storeProblem !== '')
            this._logger.warn(this._storeProblem);
        this._selection = this._store.getSelection();

        this._loadProfile();
        await this._scanCatalog(true);
        this._syncFromSettings();
        this._listDisposable.push(vscode.workspace.onDidChangeConfiguration((event) => this._onConfigurationChanged(event)));
        this._listDisposable.push(this._buildContext.onDidChange(() => this._notifyView()));
        // CMake Tools 의 디버그 단추는 이 확장을 거치지 않고 `cmake.debugConfig` 를 읽는다 — 디버그 세션이 뜨는 것을 듣고 최근 값을 적는다.
        this._listDisposable.push(vscode.debug.onDidStartDebugSession((session) => {
            if (this._hasPassedArguments(session.configuration.args))
                this._recordLaunch();
        }));
        this._initializationError = '';
        this._bInitialized = true;
        this._notifyView();
    }

    /** @brief 디버그 구성의 인자(@p listLaunched)에 지금 고른 인자가 모두 들었는지 묻습니다 — 이 확장의 인자를 받지 않은 세션(파이썬 · 다른 프로젝트)을 가립니다. */
    _hasPassedArguments(listLaunched) {
        return Array.isArray(listLaunched) && this._composeCommandLine().listArgument.every((text) => listLaunched.includes(text));
    }

    /** @brief 실행 · 디버그를 시작할 때 부릅니다: 지금 넘어가는 값을 최근 값으로 적습니다(`RecentValue`). 초기화된 뒤에만 부릅니다. */
    _recordLaunch() {
        if (this._store.recordRecentValues(this._catalog, this._selection, this._makeOptions()) === false)
            return;
        this._notifyView();
        this._scheduleFlush();
    }

    /** @brief 타이머 · 구독을 풉니다. 미뤄 둔 쓰기는 바로 시작합니다(끝까지 기다리지는 못한다). */
    dispose() {
        if (this._writeTimer !== null)
            void this.flush();
        clearTimeout(this._rescanTimer);
        for (const disposable of this._listDisposable.concat(this._listWatcherDisposable))
            disposable.dispose();
        this._listDisposable = [];
        this._listWatcherDisposable = [];
        this._buildContext.dispose();
        this._viewEmitter.dispose();
    }

    /**
     * @brief 웹뷰가 보낸 의도 하나를 처리합니다. 모르는 의도는 출력 창에 남기고 버립니다.
     * @details 선택을 고치는 의도는 `SelectionEdit` 의 함수가 맡습니다. 그 밖의 의도는 소스 줄 열기(`openLocation`) 하나이고,
     *          단추는 의도가 아니라 명령으로 옵니다(`LaunchArgumentViewProvider`).
     */
    async handleMessage(message) {
        if (message === null || typeof message !== 'object' || typeof message.type !== 'string')
            return;
        const edit = SelectionEdit.findSelectionEdit(message.type);
        if (edit === null && message.type !== kOpenLocationIntent) {
            this._logger.warn(`unknown view message: ${message.type}`);
            return;
        }
        if (this._bInitialized === false) {
            this._logger.warn(`view message before initialization is ignored: ${message.type}`);
            return;
        }
        try {
            if (edit === null)
                await this._openLocation(message);
            else if (edit(this._selection, message, this._catalog, this._makeOptions()))
                this._commitChange();
        } catch (error) {
            this._logger.error(`${message.type} failed: ${error.stack || error.message}`);
            void vscode.window.showErrorMessage(`Launch Args: ${message.type} 실패 — ${error.message}`);
        }
    }

    /**
     * @brief 미뤄 둔 쓰기를 지금 합니다: `cmake.debugConfig`(바뀌었으면) · 상태 파일. 실행 · 디버그 전에 기다립니다.
     * @details 초기화 전에는 쓰지 않습니다 — 설정을 읽어 들이기 전의 선택은 상태 파일의 옛 값이라, 쓰면 사용자의 `cmake.debugConfig` 를 덮습니다.
     */
    flush() {
        clearTimeout(this._writeTimer);
        this._writeTimer = null;
        if (this._bInitialized === false)
            return this._writeChain;
        const write = () => this._writeNow();
        this._writeChain = this._writeChain.then(write, write);
        return this._writeChain;
    }

    /** @brief 프로필과 소스를 캐시 없이 처음부터 다시 읽고 빌드 문맥을 다시 묻습니다(명령 `Rescan Source`). */
    async refresh() {
        await this._reloadCatalog(false);
    }

    /**
     * @brief 프로필을 다시 읽고 카탈로그를 다시 만듭니다.
     * @param bReuseCached 바뀌지 않은 소스 파일의 결과를 캐시에서 가져올지입니다(프로필이 바뀐 때는 서명이 달라 어차피 다시 읽는다).
     */
    async _reloadCatalog(bReuseCached) {
        await this.whenInitialized();
        await this._runCatalogWork(async () => {
            this._loadProfile();
            await this._scanCatalog(bReuseCached);
            if (LaunchArgumentUtil.adoptKnownCustomArguments(this._selection, this._catalog, this._makeOptions()))
                this._scheduleFlush();
            this._notifyView();
        });
        await this._buildContext.refresh();
    }

    /** @brief 이벤트에서 시작한 다시 읽기의 실패를 출력 창에 남깁니다(기다리는 쪽이 없다). */
    _logReloadFailure(error) {
        this._logger.error(`reload failed: ${error.stack || error.message}`);
    }

    /** @brief 고른 인자로 실행 대상을 셸 없이 띄웁니다. */
    async run() {
        this._recordLaunch();
        await this.flush();
        const composed = this._composeCommandLine();
        await this._runner.run(composed.listArgument, LaunchArgumentUtil.composeEnvironment(this._selection));
    }

    /** @brief 설정 쓰기를 끝낸 뒤 CMake Tools 디버그를 시작합니다. */
    async debug() {
        this._recordLaunch();
        await this.flush();
        await this._runner.debug();
    }

    /**
     * @brief 디버그 구성에 넣을 지금 선택의 인자 · 환경 변수입니다(`DebugConfigurationInjector` 가 F5 순간에 부른다).
     * @details 아직 첫 스캔 전이면 끝날 때까지 기다리고, 초기화가 지면 거절합니다 — 비어 있거나 낡은 채로 넣으면 다른 인자로 뜬다.
     */
    async makeLaunchPayload() {
        try {
            await this.whenInitialized();
        } catch (error) {
            throw new Error(`Launch Args 가 시작하지 못해 인자를 넣을 수 없습니다: ${error.message}`);
        }
        this._recordLaunch();
        return {
            listArgument: this._composeCommandLine().listArgument,
            listEnvironment: LaunchArgumentUtil.composeEnvironment(this._selection),
        };
    }

    /**
     * @brief 묻는 명령(`LaunchArgumentPicker`)이 목록을 만들 때 읽는 지금 상태입니다. 받은 쪽은 읽기만 하고, 고치는 것은 `handleMessage` 로 합니다.
     * @return `{ catalog, selection, profile, options, buildContext, mapRecentValue, workspaceRoot }`
     */
    getPickContext() {
        return {
            catalog: this._catalog,
            selection: this._selection,
            profile: this._profile,
            options: this._makeOptions(),
            buildContext: this._buildContext.getContext(),
            mapRecentValue: this._store.getRecentValueMap(),
            workspaceRoot: this._workspaceFolder.uri.fsPath,
        };
    }

    /** @brief 상태 표시줄이 쓰는 요약입니다: 인자 수 · 환경 변수 수 · 뺀 항목 수 · 셸 한 줄. */
    makeCommandLineSummary() {
        const composed = this._composeCommandLine();
        return {
            argumentCount: composed.listArgument.length,
            environmentCount: LaunchArgumentUtil.composeEnvironment(this._selection).length,
            issueCount: composed.listIssue.length,
            shellText: LaunchArgumentUtil.makeShellCommandLine(composed.listArgument),
        };
    }

    /** @brief 명령줄을 셸에 붙여 넣을 수 있는 한 줄로 클립보드에 넣습니다. */
    async copyCommandLine() {
        const shellText = LaunchArgumentUtil.makeShellCommandLine(this._composeCommandLine().listArgument);
        await vscode.env.clipboard.writeText(shellText);
        vscode.window.setStatusBarMessage(`$(copy) 명령줄을 복사했습니다: ${shellText === '' ? '(비어 있음)' : shellText}`, 4000);
    }

    /** @brief 모든 항목을 끕니다. 값은 기억합니다. */
    async disableAll() {
        await this.handleMessage({ type: 'disableAll' });
    }

    /** @brief 상태 파일(꺼진 값 · 프리셋 · 최근 값)을 지웁니다. 지금 켜진 것은 설정에 남아 있으므로 다시 읽어 들입니다. */
    async resetState() {
        const answer = await vscode.window.showWarningMessage('체크를 푼 항목의 값 · 프리셋 · 최근 값을 모두 지울까요? 지금 체크된 항목은 그대로 남습니다.', { modal: true }, kDeleteActionLabel);
        if (answer !== kDeleteActionLabel)
            return;
        await this._store.deleteFile();
        this._storeProblem = '';
        const setting = this._writer.read();
        this._selection = LaunchArgumentUtil.importCommandLine(setting.listArgument, setting.listEnvironment, this._catalog, LaunchArgumentUtil.makeEmptySelection(), this._makeOptions());
        this._lastWrittenSignature = makeSignatureInternal(setting.listArgument, setting.listEnvironment);
        this._commitChange();
    }

    /** @brief 소스 파일 변경을 받아 둡니다. 모아서 `kRescanDelayMs` 뒤에 그 파일들만 다시 읽습니다. */
    queueRescan(uri) {
        this._uniquePendingRescanPath.add(uri.fsPath);
        clearTimeout(this._rescanTimer);
        this._rescanTimer = setTimeout(() => this._rescanPending().catch((error) => this._logReloadFailure(error)), kRescanDelayMs);
    }

    /**
     * @brief 웹뷰에 보낼 화면 상태를 만듭니다.
     * @param bIncludeCatalog 카탈로그를 함께 실을지입니다(웹뷰가 행을 다시 만들어야 할 때만).
     */
    makeViewState(bIncludeCatalog) {
        const context = this._buildContext.getContext();
        const composed = this._composeCommandLine();
        const mapNote = {};
        const uniqueKnownVariable = new Set();
        for (const variable of this._catalog.listGlobalVariable) {
            uniqueKnownVariable.add(variable.name);
            const note = LaunchArgumentUtil.computeGlobalVariableNote(variable, this._profile, context, this._selection, this._catalog);
            if (note !== null)
                mapNote[`gv:${variable.name}|${variable.variantName}`] = note;
        }
        const uniqueKnownArgument = new Set(this._catalog.listArgument.map((argument) => argument.name));

        const state = {
            type: 'state',
            bInitialized: this._bInitialized,
            catalogVersion: this._catalogVersion,
            selection: {
                globalVariable: makeObjectFromMapInternal(this._selection.mapGlobalVariable),
                argument: makeObjectFromMapInternal(this._selection.mapArgument),
                exclusiveChoice: Object.fromEntries(this._selection.mapExclusiveChoice),
                listCustomArgument: this._selection.listCustomArgument.map((item) => ({ ...item })),
                listEnvironment: this._selection.listEnvironment.map((item) => ({ ...item })),
            },
            listUnknownGlobalVariable: Array.from(this._selection.mapGlobalVariable.keys()).filter((name) => uniqueKnownVariable.has(name) === false).sort(),
            listUnknownArgument: Array.from(this._selection.mapArgument.keys()).filter((name) => uniqueKnownArgument.has(name) === false).sort(),
            context,
            profile: {
                name: this._profile.name,
                source: this._profileSource,
                bHasCatalogSource: CatalogProfile.hasCatalogSource(this._profile),
                listStatusText: this._makeStatusTextList(context),
                mapModuleLabel: this._profile.module.mapLabel,
                commandLine: this._profile.commandLine,
                // 값을 파일에서 고르는 항목 이름 — 웹뷰가 그 행에 "고르기" 단추를 단다.
                listValueSourceGlobalVariable: this._profile.listValueSource.flatMap((valueSource) => valueSource.listGlobalVariable),
                listValueSourceArgument: this._profile.listValueSource.flatMap((valueSource) => valueSource.listArgument),
            },
            commandLine: {
                listArgument: composed.listArgument,
                listIssue: composed.listIssue,
                shellText: LaunchArgumentUtil.makeShellCommandLine(composed.listArgument),
                listEnvironment: LaunchArgumentUtil.composeEnvironment(this._selection),
            },
            bPowerShellSplit: LaunchArgumentUtil.hasPowerShellSplitArgument(composed.listArgument),
            mapNote,
            // 항목마다 최근에 넘긴 값(`RecentValue` 의 키 → 값 글 배열) — 웹뷰가 글 칸의 제안 목록으로 쓴다.
            mapRecentValue: Object.fromEntries(this._store.getRecentValueMap()),
            listPreset: this.getPresetList(),
            listBanner: this._makeBannerList(),
        };
        if (bIncludeCatalog)
            state.catalog = this._catalog;
        return state;
    }

    /** @brief 프로필 `status` 로 머리글에 보일 빌드 문맥 글(예: `Dev` · `게임 Hub`)을 만듭니다. */
    _makeStatusTextList(context) {
        const listText = [];
        for (const status of this._profile.listStatus) {
            if ((status.cacheVariable in context.mapCacheValue) === false)
                continue;
            const value = context.mapCacheValue[status.cacheVariable];
            if (status.whenTrue !== '' || status.whenFalse !== '') {
                const text = LaunchArgumentUtil.isCmakeTrue(value) ? status.whenTrue : status.whenFalse;
                if (text !== '')
                    listText.push(text);
            } else {
                listText.push(status.label === '' ? value : `${status.label} ${value}`);
            }
        }
        return listText;
    }

    /** @brief 명령줄 규칙 · 빌드 캐시 값을 한데 묶은 옵션입니다(`LaunchArgumentUtil` 이 받는 모양). */
    _makeOptions() {
        return {
            commandLine: this._profile.commandLine,
            namePrefix: this._profile.globalVariable.namePrefix,
            mapCacheValue: this._buildContext.getContext().mapCacheValue,
        };
    }

    /** @brief 프로필 설정값입니다(객체 · 파일 경로 · 없음). */
    _readProfileSetting() {
        return vscode.workspace.getConfiguration(kProfileSection, this._workspaceFolder.uri).get(kProfileKey);
    }

    /**
     * @brief 설정 `launchArgs.catalog` 에서 프로필을 읽고, 스캐너 · 빌드 문맥 · 파일 감시를 그 프로필로 갈아 끼웁니다.
     */
    _loadProfile() {
        const settingValue = this._readProfileSetting();
        const loaded = CatalogProfile.loadProfile(settingValue, this._workspaceFolder.uri.fsPath);
        this._profile = loaded.profile;
        this._profileSource = loaded.sourceText;
        this._listProfileProblem = loaded.problem === '' ? loaded.profile.listProblem.slice() : [loaded.problem];
        for (const problem of this._listProfileProblem)
            this._logger.warn(`profile: ${problem}`);
        this._logger.info(`profile: ${this._profile.name || '(unnamed)'} from ${this._profileSource || '(none)'}`);
        this._scanner = new CatalogScanner(this._workspaceFolder.uri.fsPath, this._profile);
        this._buildContext.setCacheVariableNameList(CatalogProfile.collectCacheVariableNames(this._profile));

        for (const disposable of this._listWatcherDisposable)
            disposable.dispose();
        this._listWatcherDisposable = [];
        const listGlob = this._scanner.getWatchGlobList();
        if (typeof settingValue === 'string' && settingValue !== '')
            listGlob.push(settingValue.replace(/\\/g, '/'));
        for (const glob of listGlob) {
            const watcher = vscode.workspace.createFileSystemWatcher(new vscode.RelativePattern(this._workspaceFolder, glob));
            const onFileChanged = (uri) => this.queueRescan(uri);
            this._listWatcherDisposable.push(watcher, watcher.onDidChange(onFileChanged), watcher.onDidCreate(onFileChanged), watcher.onDidDelete(onFileChanged));
        }
    }

    /** @brief 경로가 프로필 파일인지 묻습니다(그 파일이 바뀌면 프로필부터 다시 읽는다). */
    _isProfileFile(filePath) {
        const settingValue = this._readProfileSetting();
        if (typeof settingValue !== 'string' || settingValue === '')
            return false;
        const profileUri = vscode.Uri.joinPath(this._workspaceFolder.uri, ...settingValue.replace(/\\/g, '/').split('/'));
        return vscode.Uri.file(filePath).fsPath.toLowerCase() === profileUri.fsPath.toLowerCase();
    }

    /** @brief 지금 화면에 띄울 알림 띠 목록입니다. */
    _makeBannerList() {
        const listBanner = [];
        if (this._bInitialized === false && this._initialization === null && this._initializationError !== '')
            listBanner.push({ level: 'error', text: `시작하지 못했습니다: ${this._initializationError} — 명령 "Rescan Source" 로 다시 시작합니다.` });
        else if (this._bInitialized === false)
            listBanner.push({ level: 'info', text: '소스에서 전역 변수와 인자를 읽는 중입니다…' });
        if (vscode.extensions.getExtension(kCmakeToolsExtensionId) === undefined)
            listBanner.push({ level: 'error', text: 'CMake Tools 확장이 없습니다. 인자를 cmake.debugConfig 에 쓸 수 없고 실행 · 디버그도 할 수 없습니다.' });
        if (this._writeError !== '')
            listBanner.push({ level: 'error', text: `CMake Tools 설정에 쓰지 못했습니다: ${this._writeError}` });
        if (this._storeProblem !== '')
            listBanner.push({ level: 'warning', text: this._storeProblem });
        for (const problem of this._listProfileProblem)
            listBanner.push({ level: 'warning', text: `프로필: ${problem}` });
        if (this._catalog.listProblem.length > 0)
            listBanner.push({ level: 'warning', text: `소스에서 읽지 못한 것이 ${this._catalog.listProblem.length} 개 있습니다 — 출력 창 "Launch Args" 를 보세요.` });
        return listBanner;
    }

    /** @brief 지금 선택의 명령줄입니다. */
    _composeCommandLine() {
        return LaunchArgumentUtil.composeCommandLine(this._catalog, this._selection, this._makeOptions());
    }

    /** @brief 소스 전체를 훑어 카탈로그를 바꿉니다. 캐시가 있으면 바뀐 파일만 읽습니다. */
    async _scanCatalog(bReuseCached) {
        const startTime = Date.now();
        const scanned = await this._scanner.scanAll(this._scanCache, bReuseCached);
        if (scanned.cacheProblem !== '')
            this._logger.warn(`scan cache was not saved, the next start reads every source again: ${scanned.cacheProblem}`);
        this._catalog = this._scanner.makeCatalog();
        this._catalogVersion += 1;
        this._logger.info(`scanned ${this._catalog.listGlobalVariable.length} global variables and ${this._catalog.listArgument.length} arguments in ${Date.now() - startTime} ms`
            + ` (${scanned.fileCount} files, ${scanned.cachedCount} unchanged since the last scan)`);
        for (const problem of this._catalog.listProblem)
            this._logger.warn(problem);
    }

    /** @brief 받아 둔 소스 경로들을 다시 읽고, 카탈로그가 바뀌었으면 화면을 고칩니다. */
    async _rescanPending() {
        await this.whenInitialized();
        const listPath = Array.from(this._uniquePendingRescanPath);
        this._uniquePendingRescanPath.clear();
        if (listPath.some((filePath) => this._isProfileFile(filePath))) {
            this._logger.info('profile file changed - reloading the profile');
            await this._reloadCatalog(true);
            return;
        }
        await this._runCatalogWork(() => this._rescanFiles(listPath));
    }

    /** @brief 소스 파일 몇 개만 다시 읽습니다. `_runCatalogWork` 안에서만 부릅니다. */
    async _rescanFiles(listPath) {
        let bChanged = false;
        for (const filePath of listPath) {
            if (await this._scanner.rescanFile(filePath))
                bChanged = true;
        }
        if (bChanged === false)
            return;
        const previousSignature = JSON.stringify(this._catalog);
        this._catalog = this._scanner.makeCatalog();
        if (JSON.stringify(this._catalog) === previousSignature)
            return;
        this._catalogVersion += 1;
        this._logger.info(`catalog updated from ${listPath.length} changed file(s)`);
        if (LaunchArgumentUtil.adoptKnownCustomArguments(this._selection, this._catalog, this._makeOptions()))
            this._scheduleFlush();
        this._notifyView();
    }

    /**
     * @brief 설정의 명령줄이 지금 선택과 다르면 설정을 원본으로 읽어 들입니다(시작할 때 — 닫혀 있는 동안 바뀌었을 수 있다).
     * @return 읽어 들였으면 true 입니다.
     */
    _syncFromSettings() {
        const setting = this._writer.read();
        const settingSignature = makeSignatureInternal(setting.listArgument, setting.listEnvironment);
        const composedSignature = makeSignatureInternal(this._composeCommandLine().listArgument, LaunchArgumentUtil.composeEnvironment(this._selection));
        this._lastWrittenSignature = settingSignature;
        if (settingSignature === composedSignature)
            return false;
        this._logger.info('cmake.debugConfig differs from the saved selection - importing it');
        this._selection = LaunchArgumentUtil.importCommandLine(setting.listArgument, setting.listEnvironment, this._catalog, this._selection, this._makeOptions());
        this._scheduleFlush();
        return true;
    }

    /** @brief 설정 변경 이벤트입니다. 자기 쓰기의 메아리가 아니면 읽어 들입니다. */
    _onConfigurationChanged(event) {
        if (event.affectsConfiguration(`${kProfileSection}.${kProfileKey}`, this._workspaceFolder.uri)) {
            this._logger.info('launchArgs.catalog changed - reloading the profile');
            this._reloadCatalog(true).catch((error) => this._logReloadFailure(error));
            return;
        }
        if (this._writer.isAffectedBy(event) === false)
            return;
        const setting = this._writer.read();
        const signature = makeSignatureInternal(setting.listArgument, setting.listEnvironment);
        if (signature === this._lastWrittenSignature)
            return;
        this._logger.info('cmake.debugConfig changed outside this view - importing it');
        this._selection = LaunchArgumentUtil.importCommandLine(setting.listArgument, setting.listEnvironment, this._catalog, this._selection, this._makeOptions());
        this._lastWrittenSignature = signature;
        this._scheduleFlush();
        this._notifyView();
    }

    /** @brief 설정 · 상태 파일 쓰기 본체입니다. `flush` 의 사슬 안에서만 부릅니다. */
    async _writeNow() {
        const composed = this._composeCommandLine();
        const listEnvironment = LaunchArgumentUtil.composeEnvironment(this._selection);
        const signature = makeSignatureInternal(composed.listArgument, listEnvironment);
        if (signature !== this._lastWrittenSignature) {
            const previousSignature = this._lastWrittenSignature;
            this._lastWrittenSignature = signature;   // 쓰는 도중에 오는 변경 이벤트를 메아리로 알아보게 먼저 바꾼다
            try {
                await this._writer.write(composed.listArgument, listEnvironment);
                this._logger.info(`cmake.debugConfig.args = ${JSON.stringify(composed.listArgument)}`);
                if (this._writeError !== '') {
                    this._writeError = '';
                    this._notifyView();
                }
            } catch (error) {
                this._lastWrittenSignature = previousSignature;
                this._writeError = error.message;
                this._logger.error(`failed to write cmake.debugConfig: ${error.message}`);
                this._notifyView();
            }
        }
        try {
            await this._store.save(this._selection);
        } catch (error) {
            this._logger.error(`failed to save selection state: ${error.message}`);
        }
    }

    /** @brief 선택을 바꾼 뒤 부릅니다: 화면은 바로, 디스크는 미뤄서. */
    _commitChange() {
        this._notifyView();
        this._scheduleFlush();
    }

    /** @brief 디스크 쓰기를 `kWriteDelayMs` 뒤로 미룹니다(그 사이 변경은 한 번에 쓴다). */
    _scheduleFlush() {
        clearTimeout(this._writeTimer);
        this._writeTimer = setTimeout(() => void this.flush(), kWriteDelayMs);
    }

    /** @brief 화면 상태가 바뀌었다고 알립니다. */
    _notifyView() {
        this._viewEmitter.fire();
    }

    /**
     * @brief 프리셋 목록입니다 — 내 프리셋(상태 파일, 만든 순서) 다음에 공유 프리셋(프로필 `presets`, 저장소와 함께 간다).
     * @return `[{ name, bShared, description, createdAt, argumentCount, shellText }]` — `shellText` 는 불러오면 넘어갈 명령줄입니다.
     */
    getPresetList() {
        const options = this._makeOptions();
        const listPreset = [];
        for (const preset of this._store.getPresetList()) {
            const listArgument = LaunchArgumentUtil.composeCommandLine(this._catalog, preset.selection, options).listArgument;
            listPreset.push({ name: preset.name, bShared: false, description: '', createdAt: preset.createdAt, argumentCount: listArgument.length, shellText: LaunchArgumentUtil.makeShellCommandLine(listArgument) });
        }
        for (const preset of this._profile.listPreset)
            listPreset.push({ name: preset.name, bShared: true, description: preset.description, createdAt: '', argumentCount: preset.listArgument.length, shellText: LaunchArgumentUtil.makeShellCommandLine(preset.listArgument) });
        return listPreset;
    }

    /** @brief 지금 선택을 이름 붙여 내 프리셋으로 둡니다(같은 이름은 덮어쓴다). @return 두었으면 true, 이름이 비었으면 false 입니다. */
    async savePresetByName(name) {
        const trimmed = String(name).trim();
        if (trimmed === '')
            return false;
        this._store.putPreset(trimmed, this._selection);
        this._notifyView();
        await this.flush();
        return true;
    }

    /**
     * @brief 프리셋을 지금 선택으로 불러옵니다.
     * @details 내 프리셋은 저장한 선택 그대로(꺼 둔 값까지)이고, 공유 프리셋은 명령줄이라 지금 선택을 모두 끈 뒤 읽어 들입니다 —
     *          프리셋에 없는 항목(사용자 인자 · 환경 변수도)은 꺼진 채 값이 남고, 카탈로그가 모르는 글은 사용자 인자가 됩니다.
     * @return 불러왔으면 true, 그 이름이 없으면 false 입니다.
     */
    loadPresetByName(name, bShared) {
        if (bShared) {
            const preset = this._profile.listPreset.find((item) => item.name === name);
            if (preset === undefined)
                return false;
            const selectionOff = LaunchArgumentUtil.cloneSelection(this._selection);
            SelectionEdit.findSelectionEdit('disableAll')(selectionOff);
            this._selection = LaunchArgumentUtil.importCommandLine(preset.listArgument, preset.listEnvironment, this._catalog, selectionOff, this._makeOptions());
        } else {
            const selection = this._store.findPreset(name);
            if (selection === null)
                return false;
            this._selection = selection;
            LaunchArgumentUtil.adoptKnownCustomArguments(this._selection, this._catalog, this._makeOptions());
        }
        this._commitChange();
        return true;
    }

    /** @brief 내 프리셋을 지웁니다(확인은 부른 쪽이 받는다). @return 지웠으면 true 입니다. */
    async deletePresetByName(name) {
        if (this._store.removePreset(name) === false)
            return false;
        this._notifyView();
        await this.flush();
        return true;
    }

    /** @brief 항목이 정의된 소스 줄을 엽니다. 저장소 밖 경로는 열지 않습니다. */
    async _openLocation(message) {
        const relativePath = String(message.relativePath);
        if (relativePath.includes('..') || /^[A-Za-z]:|^[\\/]/.test(relativePath))
            return;
        const uri = vscode.Uri.joinPath(this._workspaceFolder.uri, ...relativePath.split('/'));
        const lineIndex = Math.max(0, Number(message.lineNumber) - 1);
        await vscode.window.showTextDocument(uri, { selection: new vscode.Range(lineIndex, 0, lineIndex, 0), preview: true });
    }
}

module.exports = {
    LaunchArgumentController,
};
