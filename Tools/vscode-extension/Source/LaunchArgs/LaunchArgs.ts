/**
 * @file LaunchArgs.ts
 * @brief CMake 작업 폴더를 골라 컨트롤러 · 웹뷰 · 상태 표시줄을 잇습니다.
 * @details 어느 CMake 프로젝트에서나 돕니다. 카탈로그(전역 변수 · 인자 목록)는 설정 `launchArgs.catalog` 의 프로필이 있을 때만
 *          생기고, 없으면 사용자 인자 · 환경 변수 · 프리셋 · 실행 · 디버그만 됩니다. 시작은 기다리지 않습니다(스캔은 뒤에서 돈다).
 */

import * as fs from 'fs';
import * as path from 'path';
import * as vscode from 'vscode';

import type { Feature, FeatureInfo } from '../Common/Feature';
import { kListCommand, kViewId } from './Commands';
import { DebugConfigurationInjector } from './DebugConfigurationInjector';
import { LaunchArgumentController } from './LaunchArgumentController';
import { LaunchArgumentPicker } from './LaunchArgumentPicker';
import { LaunchArgumentViewProvider } from './LaunchArgumentViewProvider';
import { QuickPickPrompt } from './QuickPickPrompt';
import { ScanCache } from './ScanCache';
import { StatusBarIndicator } from './StatusBarIndicator';

const kScanCacheFileName = 'CatalogScan.json';

/** @brief 작업 폴더 중 CMake 프로젝트를 찾습니다. 없으면 첫 파일 시스템 폴더, 그것도 없으면 null 입니다. */
function findWorkspaceFolder(listRootFile: readonly string[]): vscode.WorkspaceFolder | null {
    const listFolder = (vscode.workspace.workspaceFolders ?? []).filter((folder) => folder.uri.scheme === 'file');
    return listFolder.find((folder) => listRootFile.some((fileName) => fs.existsSync(path.join(folder.uri.fsPath, fileName)))) ?? listFolder[0] ?? null;
}

export class LaunchArgs implements Feature {
    readonly logger: vscode.LogOutputChannel;
    readonly controller: LaunchArgumentController;
    readonly picker: LaunchArgumentPicker;
    readonly provider: LaunchArgumentViewProvider;
    readonly injector: DebugConfigurationInjector;
    /** @brief 첫 스캔과 CMake Tools 문맥 읽기입니다. 지지 않습니다(실패는 출력 창에 남긴다). */
    readonly initialization: Promise<void>;
    private readonly _listDisposable: vscode.Disposable[];

    constructor(context: vscode.ExtensionContext, private readonly _info: FeatureInfo, workspaceFolder: vscode.WorkspaceFolder) {
        this.logger = vscode.window.createOutputChannel(_info.displayName, { log: true });
        // 스캔 캐시는 작업 영역 저장 폴더(저장소 밖)에 둔다. 확장 판이 바뀌면 스캔 논리가 달라졌을 수 있어 버린다.
        const scanCache = context.storageUri === undefined ? null : new ScanCache(path.join(context.storageUri.fsPath, kScanCacheFileName), context.extension.packageJSON.version);
        this.controller = new LaunchArgumentController(workspaceFolder, this.logger, scanCache);
        this.picker = new LaunchArgumentPicker(this.controller, new QuickPickPrompt());
        this.provider = new LaunchArgumentViewProvider(context.extensionUri, this.controller, kListCommand.map(({ id }) => `${_info.prefix}.${id}`));
        this.injector = new DebugConfigurationInjector(this.controller, this.logger);
        this._listDisposable = [
            vscode.window.registerWebviewViewProvider(kViewId, this.provider, { webviewOptions: { retainContextWhenHidden: true } }),
            new StatusBarIndicator(this.controller, kViewId),
            this.provider,
            this.controller,
            this.logger,
        ];
        this._setActive(true);
        this.initialization = this.controller.initialize().catch((error) => this.logger.error(`initialization failed: ${error.stack || error.message}`));
    }

    resolveDebugConfiguration(config: vscode.DebugConfiguration): Promise<vscode.DebugConfiguration> {
        return this.injector.resolveDebugConfiguration(config);
    }

    dispose(): void {
        this._setActive(false);
        this._listDisposable.forEach((disposable) => disposable.dispose());
    }

    private _setActive(bActive: boolean): void {
        void vscode.commands.executeCommand('setContext', this._info.when!, bActive);
    }
}

export function activate(context: vscode.ExtensionContext, info: FeatureInfo): LaunchArgs | null {
    const workspaceFolder = findWorkspaceFolder(info.listRootFile);
    return workspaceFolder === null ? null : new LaunchArgs(context, info, workspaceFolder);
}
