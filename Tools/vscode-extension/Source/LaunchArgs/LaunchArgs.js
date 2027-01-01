'use strict';

/**
 * @file LaunchArgs.js
 * @brief 확장 진입점입니다 — CMake 작업 폴더를 골라 컨트롤러 · 웹뷰 · 명령을 잇습니다.
 * @details 어느 CMake 프로젝트에서나 돕니다. 카탈로그(전역 변수 · 인자 목록)는 설정 `launchArgs.catalog` 의 프로필이 있을 때만
 *          생기고, 없으면 사용자 인자 · 환경 변수 · 프리셋 · 실행 · 디버그만 됩니다. 시작은 기다리지 않습니다(스캔은 뒤에서 돈다).
 *          명령 · 뷰를 적는 곳은 package.json 하나입니다: 명령 `launchArgs.<이름>` 은 컨트롤러의 같은 이름 메서드에 걸리고(`registerCommandInternal`),
 *          뷰 id 도 package.json 에서 읽습니다. 명령 팔레트에 보일지는 명령의 `enablement` 가 정합니다(팔레트는 꺼진 명령을 보이지 않는다).
 */

const fs = require('fs');
const path = require('path');
const vscode = require('vscode');

const { DebugConfigurationInjector } = require('./DebugConfigurationInjector');
const { LaunchArgumentController } = require('./LaunchArgumentController');
const { LaunchArgumentPicker } = require('./LaunchArgumentPicker');
const { LaunchArgumentViewProvider } = require('./LaunchArgumentViewProvider');
const { QuickPickPrompt } = require('./QuickPickPrompt');
const { ScanCache } = require('./ScanCache');
const { StatusBarIndicator } = require('./StatusBarIndicator');

const kContextKey = 'launchArgs.isActive';
const kOutputChannelName = 'Launch Args';
const kScanCacheFileName = 'CatalogScan.json';
/** @brief CMake 프로젝트 루트를 알아보는 파일입니다. */
const kListCmakeRootFile = ['CMakePresets.json', 'CMakeLists.txt'];

/** @brief 작업 폴더 중 CMake 프로젝트를 찾습니다. 없으면 첫 파일 시스템 폴더, 그것도 없으면 null 입니다. */
function findWorkspaceFolderInternal() {
    const listFolder = (vscode.workspace.workspaceFolders === undefined ? [] : vscode.workspace.workspaceFolders).filter((folder) => folder.uri.scheme === 'file');
    for (const folder of listFolder) {
        if (kListCmakeRootFile.some((fileName) => fs.existsSync(path.join(folder.uri.fsPath, fileName))))
            return folder;
    }
    return listFolder.length > 0 ? listFolder[0] : null;
}

/** @brief package.json 이 기여하는 웹뷰 뷰의 id 입니다(뷰는 하나다). */
function findViewIdInternal(packageJson) {
    for (const listView of Object.values(packageJson.contributes.views)) {
        const view = listView.find((item) => item.type === 'webview');
        if (view !== undefined)
            return view.id;
    }
    throw new Error('package.json contributes.views 에 웹뷰 뷰가 없습니다');
}

/**
 * @brief package.json 의 명령마다 같은 이름 메서드를 겁니다(`launchArgs.run` → `controller.run()`, `launchArgs.pickValue` → `picker.pickValue()`).
 * @details 명령을 더하는 곳은 package.json `contributes.commands` 한 줄과 그 메서드입니다. 메서드는 컨트롤러(상태를 바꾸는 명령)나
 *          고르기(`LaunchArgumentPicker`, 사용자에게 묻는 명령)에 두고, 어디에도 없으면 켜질 때 던집니다.
 *          명령은 첫 스캔이 끝난 뒤에 돌고(`whenInitialized`), 실패는 출력 창과 알림에 남깁니다 — 팔레트 · 단축키 · 웹뷰 단추가 같은 길을 탑니다.
 * @return 명령 id 목록입니다(웹뷰가 부를 수 있는 명령).
 */
function registerCommandInternal(context, controller, picker, logger) {
    const listCommandId = [];
    for (const contribution of context.extension.packageJSON.contributes.commands.filter(({ command }) => command.startsWith('launchArgs.'))) {
        const commandId = contribution.command;
        const methodName = commandId.slice(commandId.indexOf('.') + 1);
        const owner = [controller, picker].find((candidate) => typeof candidate[methodName] === 'function');
        if (owner === undefined)
            throw new Error(`package.json 의 명령 ${commandId} 를 처리할 메서드 ${methodName}() 가 LaunchArgumentController · LaunchArgumentPicker 에 없습니다`);
        listCommandId.push(commandId);
        context.subscriptions.push(vscode.commands.registerCommand(commandId, async (...listArgument) => {
            try {
                await controller.whenInitialized();
                return await owner[methodName](...listArgument);
            } catch (error) {
                logger.error(`${commandId} failed: ${error.stack || error.message}`);
                void vscode.window.showErrorMessage(`Launch Args: ${contribution.title} 실패 — ${error.message}`);
                return undefined;
            }
        }));
    }
    return listCommandId;
}

/**
 * @brief VS Code 가 확장을 켤 때 부릅니다.
 * @return 테스트가 쓰는 내부 손잡이 `{ controller, initialization, injector, provider }` 입니다. 작업 폴더가 없으면 undefined 입니다.
 */
async function activate(context) {
    const workspaceFolder = findWorkspaceFolderInternal();
    await vscode.commands.executeCommand('setContext', kContextKey, workspaceFolder !== null);
    if (workspaceFolder === null)
        return undefined;

    const packageJson = context.extension.packageJSON;
    const viewId = findViewIdInternal(packageJson);
    const logger = vscode.window.createOutputChannel(kOutputChannelName, { log: true });
    // 스캔 캐시는 작업 영역 저장 폴더(저장소 밖)에 둔다. 확장 판이 바뀌면 스캔 논리가 달라졌을 수 있어 버린다.
    const scanCache = context.storageUri === undefined ? null
        : new ScanCache(path.join(context.storageUri.fsPath, kScanCacheFileName), packageJson.version);
    const controller = new LaunchArgumentController(workspaceFolder, logger, scanCache);
    const listCommandId = registerCommandInternal(context, controller, new LaunchArgumentPicker(controller, new QuickPickPrompt()), logger);
    const provider = new LaunchArgumentViewProvider(context.extensionUri, controller, listCommandId);
    context.subscriptions.push(
        logger,
        controller,
        provider,
        vscode.window.registerWebviewViewProvider(viewId, provider, { webviewOptions: { retainContextWhenHidden: true } }),
    );
    const injector = new DebugConfigurationInjector(controller, logger);
    context.subscriptions.push(injector.register(), new StatusBarIndicator(controller, viewId));

    const initialization = controller.initialize().catch((error) => {
        logger.error(`initialization failed: ${error.stack || error.message}`);
    });
    return { controller, initialization, injector, provider };
}

/** @brief VS Code 가 확장을 끌 때 부릅니다. 정리는 `context.subscriptions` 가 합니다. */
function deactivate() {
}

module.exports = {
    activate,
    deactivate,
};
