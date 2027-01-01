// 확장 진입점: 기능 표(Features.ts)의 기능을 처음 쓸 때 읽고, 설정 `<앞말>.enabled` 대로 켜고 끈다.
import { existsSync } from 'node:fs';
import { join } from 'node:path';
import * as vscode from 'vscode';
import type { Feature, FeatureInfo } from './Common/Feature';
import { kListFeature } from './Features';

/** 기능 하나의 수명. 켜고 끄기가 겹쳐도 차례로 돈다. */
class FeatureHost {
    private loading: Promise<Feature | null> | null = null;
    private dropping: Promise<void> = Promise.resolve();

    constructor(private readonly context: vscode.ExtensionContext, readonly info: FeatureInfo) {}

    isEnabled(): boolean {
        return vscode.workspace.getConfiguration(this.info.prefix).get('enabled', true);
    }

    /** 기능. 아직 없으면 읽어서 켠다. 이 창에서 쓸 수 없으면 null. */
    get(): Promise<Feature | null> {
        if (this.loading !== null) return this.loading;
        const loading = this.dropping.then(async () => (await this.info.load()).activate(this.context, this.info));
        this.loading = loading;
        // 실패 · 쓸 폴더 없음은 붙들지 않는다(작업 폴더가 더해지면 다시 본다)
        const forget = (): void => {
            if (this.loading === loading) this.loading = null;
        };
        loading.then(feature => feature ?? forget(), forget);
        return loading;
    }

    /** 켜져 있고 활성화 조건이 맞으면 켠다. */
    async loadIfNeeded(): Promise<void> {
        const { prefix, displayName, listLanguage, listRootFile } = this.info;
        const isNeeded = vscode.workspace.textDocuments.some(document => listLanguage.includes(document.languageId))
            || (vscode.workspace.workspaceFolders ?? []).some(({ uri }) => uri.scheme === 'file' && listRootFile.some(file => existsSync(join(uri.fsPath, file))));
        if (this.loading !== null || !isNeeded || !this.isEnabled()) return;
        try {
            await this.get();
        } catch (error) {
            console.error(prefix, error);
            void vscode.window.showErrorMessage(`${displayName}: 켜지 못했습니다 — ${(error as Error).message}`);
        }
    }

    drop(): Promise<void> {
        if (this.loading !== null) {
            const loading = this.loading;
            this.loading = null;
            this.dropping = loading.then(feature => feature?.dispose(), () => undefined);
        }
        return this.dropping;
    }

    async runCommand(commandId: string, title: string, args: unknown[]): Promise<unknown> {
        const { prefix, displayName } = this.info;
        try {
            if (!this.isEnabled()) throw new Error(`설정 ${prefix}.enabled 가 꺼져 있습니다`);
            const feature = await this.get();
            if (feature === null) throw new Error('이 창에는 쓸 수 있는 작업 폴더가 없습니다');
            const command = (await this.info.loadCommands()).kListCommand.find(({ id }) => `${prefix}.${id}` === commandId);
            return await command!.run(feature as never, ...args);
        } catch (error) {
            console.error(commandId, error);
            void vscode.window.showErrorMessage(`${displayName}: ${title} 실패 — ${(error as Error).message}`);
            return undefined;
        }
    }
}

/** 통합 테스트가 기능의 손잡이를 얻는 창구 */
export interface Api { getFeature(prefix: string): Promise<Feature | null> }

let s_hosts: FeatureHost[] = [];

export function activate(context: vscode.ExtensionContext): Api {
    s_hosts = kListFeature.map(info => new FeatureHost(context, info));
    const loadAll = (): void => s_hosts.forEach(host => void host.loadIfNeeded());
    for (const host of s_hosts) {
        // 기능을 읽기 전에도 명령이 있어야 한다. 이름 · 제목은 명령 표에서 만든 매니페스트에서 읽는다(표를 읽으면 기능의 코드까지 읽는다)
        for (const { command, title } of context.extension.packageJSON.contributes.commands as { command: string; title: string }[]) {
            if (command.startsWith(`${host.info.prefix}.`)) context.subscriptions.push(vscode.commands.registerCommand(command, (...args) => host.runCommand(command, title, args)));
        }
        if (host.info.bOnDebug) {
            context.subscriptions.push(vscode.debug.registerDebugConfigurationProvider('*', {
                resolveDebugConfiguration: async (_folder, config) => (host.isEnabled() ? (await host.get())?.resolveDebugConfiguration?.(config) ?? config : config),
            }));
        }
    }
    context.subscriptions.push(
        vscode.workspace.onDidOpenTextDocument(loadAll),
        vscode.workspace.onDidChangeWorkspaceFolders(loadAll),
        vscode.workspace.onDidChangeConfiguration(event => {
            for (const host of s_hosts.filter(({ info }) => event.affectsConfiguration(`${info.prefix}.enabled`))) {
                if (host.isEnabled()) void host.loadIfNeeded();
                else void host.drop();
            }
        }),
    );
    loadAll();
    return { getFeature: prefix => s_hosts.find(({ info }) => info.prefix === prefix)!.get() };
}

/** 도는 셰이더 검사를 끊고 그 작업 폴더를 지울 때까지 VS Code 를 기다리게 한다. */
export async function deactivate(): Promise<void> {
    await Promise.all(s_hosts.map(host => host.drop()));
}
