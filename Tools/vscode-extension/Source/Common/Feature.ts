// 기능 하나가 진입점 · 매니페스트에 내놓는 모양. VS Code 는 형식만 쓴다 — 표를 Node 에서 읽어 매니페스트를 만들고 테스트한다.
import { existsSync } from 'node:fs';
import { join } from 'node:path';
import type * as vscode from 'vscode';

/** 디스크의 작업 폴더이고 @p listRootFile 가운데 하나가 있는가. 기능을 읽는 조건 · 기능이 다룰 폴더를 고르는 조건이다. */
export function hasRootFile(folder: vscode.WorkspaceFolder, listRootFile: readonly string[]): boolean {
    return folder.uri.scheme === 'file' && listRootFile.some(file => existsSync(join(folder.uri.fsPath, file)));
}

/** 명령 하나. 등록 · package.json 의 명령 · 단축키 · 메뉴와 README 의 표가 모두 이 줄에서 나온다. */
export interface Command<T> {
    /** `<앞말>.<id>` 가 명령 이름이다 */
    id: string;
    title: string;
    /** README 표의 설명. place · does 가 같은 이웃 명령은 한 줄로 묶인다 */
    does: string;
    /** README 의 절. 없으면 표 하나다 */
    group?: string;
    /** README 표의 커서 자리 */
    place?: string;
    icon?: string;
    key?: string;
    /** macOS 에서 다른 단축키 */
    mac?: string;
    menu?: { location: 'editor/title' | 'view/title'; when: string; group: string };
    run(feature: T, ...args: unknown[]): unknown;
}

export interface Feature {
    dispose(): void | Promise<void>;
    /** `FeatureInfo.bOnDebug` 인 기능이 디버그를 시작하기 직전에 구성을 고친다 */
    resolveDebugConfiguration?(config: vscode.DebugConfiguration): Promise<vscode.DebugConfiguration>;
}

/** 기능 표(`Features.ts`)의 한 줄 */
export interface FeatureInfo<T extends Feature = Feature> {
    /** 명령 · 설정 id 의 앞말. 폴더 이름은 이것의 PascalCase 다 */
    prefix: string;
    /** 명령 팔레트의 분류 · 설정 절 · 알림에 보이는 이름 */
    displayName: string;
    /** 설정 `<앞말>.enabled` 의 설명 */
    enabledText: string;
    /** 이 언어의 문서가 열리면 기능을 읽는다 */
    listLanguage: readonly string[];
    /** 작업 폴더에 이 파일이 있으면 기능을 읽는다 */
    listRootFile: readonly string[];
    /** 디버그를 시작할 때도 읽는다 */
    bOnDebug?: boolean;
    /** 명령을 쓸 수 있는 조건(context key) */
    when?: string;
    /** 단축키가 듣는 조건 */
    keyWhen?: string;
    /** 이 창에서 쓸 수 없으면(맞는 작업 폴더가 없다) activate 가 null 을 준다 */
    load(): Promise<{ activate(context: vscode.ExtensionContext, info: FeatureInfo): T | null | Promise<T | null> }>;
    loadCommands(): Promise<{ kListCommand: readonly Command<T>[] }>;
}
