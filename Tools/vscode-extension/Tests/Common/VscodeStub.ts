/**
 * @file VscodeStub.ts
 * @brief 단위 테스트가 확장 호스트 없이 컨트롤러 · 묻는 창 · 에셋 색인을 돌리게 하는 `vscode` 모듈 대역입니다. 테스트가 쓰는 API 만 흉내 냅니다.
 * @details 이 파일을 먼저 import 하면 그 뒤의 `require('vscode')` 가 이 대역을 받습니다(테스트 파일마다 프로세스가 따로라 새지 않는다).
 *          진짜 VS Code 의 동작(목록 거르기 · 설정 파일 쓰기)은 통합 테스트(`Integration/LaunchArgsCases.ts`)가 봅니다.
 */

import Module from 'module';
import * as path from 'path';

type Listener<T> = (value: T) => void;

class EventEmitter<T> {
    private _uniqueListener = new Set<Listener<T>>();

    readonly event = (listener: Listener<T>): { dispose(): void } => {
        this._uniqueListener.add(listener);
        return { dispose: () => this._uniqueListener.delete(listener) };
    };

    fire(value: T): void {
        for (const listener of Array.from(this._uniqueListener))
            listener(value);
    }

    dispose(): void {
        this._uniqueListener.clear();
    }
}

interface StubItem { label: string; description?: string; bTyped?: boolean }

/** @brief 고르기 창 대역입니다. 테스트가 `type` · `accept` 로 사용자를 흉내 냅니다. 목록은 거르지 않습니다. */
class StubQuickPick {
    value = '';
    items: StubItem[] = [];
    selectedItems: StubItem[] = [];
    busy = false;
    bShown = false;
    private _acceptEmitter = new EventEmitter<void>();
    private _hideEmitter = new EventEmitter<void>();
    private _valueEmitter = new EventEmitter<string>();
    readonly onDidAccept = this._acceptEmitter.event;
    readonly onDidHide = this._hideEmitter.event;
    readonly onDidChangeValue = this._valueEmitter.event;

    show(): void {
        this.bShown = true;
    }

    hide(): void {
        this.bShown = false;
        this._hideEmitter.fire();
    }

    dispose(): void {
    }

    type(text: string): void {
        this.value = text;
        this._valueEmitter.fire(text);
    }

    accept(): void {
        this._acceptEmitter.fire();
    }
}

/** @brief 설정 값입니다(`구역.이름` → 값). 테스트가 읽고 씁니다. */
export const mapSetting = new Map<string, unknown>();
/** @brief 지금까지 뜬 고르기 창입니다. */
export const listQuickPick: StubQuickPick[] = [];
export const debugSessionEmitter = new EventEmitter<{ configuration: { args: unknown } }>();
export const configurationEmitter = new EventEmitter<{ affectsConfiguration(key: string): boolean }>();
/** @brief 만든 파일 감시마다의 "생김" 이벤트입니다(만든 순서). 테스트가 `fire` 합니다. */
export const listCreateEmitter: EventEmitter<StubUri>[] = [];
const makeSilentEvent = (): { dispose(): void } => ({ dispose() {} });
interface StubUri { fsPath: string; scheme: string; toString(): string }
export const makeUri = (fsPath: string): StubUri => ({ fsPath, scheme: 'file', toString: () => fsPath });

const vscodeStub = {
    EventEmitter,
    RelativePattern: class {},
    ConfigurationTarget: { Workspace: 2, WorkspaceFolder: 3 },
    Uri: { file: makeUri, joinPath: (uri: StubUri, ...listPart: string[]) => makeUri(path.join(uri.fsPath, ...listPart)) },
    debug: { onDidStartDebugSession: debugSessionEmitter.event },
    extensions: { getExtension: () => undefined },
    window: {
        createQuickPick() {
            const quickPick = new StubQuickPick();
            listQuickPick.push(quickPick);
            return quickPick;
        },
    },
    workspace: {
        workspaceFile: undefined,
        onDidChangeConfiguration: configurationEmitter.event,
        createFileSystemWatcher() {
            const created = new EventEmitter<StubUri>();
            listCreateEmitter.push(created);
            return { onDidCreate: created.event, onDidChange: makeSilentEvent, onDidDelete: makeSilentEvent, dispose() {} };
        },
        getConfiguration: (section: string) => ({
            get: (key: string) => mapSetting.get(`${section}.${key}`),
            inspect: (key: string) => ({ workspaceValue: mapSetting.get(`${section}.${key}`) }),
            async update(key: string, value: unknown) {
                mapSetting.set(`${section}.${key}`, value);
            },
        }),
    },
};

const loader = Module as unknown as { _load(request: string, ...listRest: unknown[]): unknown };
const originalLoad = loader._load;
loader._load = function loadWithStub(this: unknown, request, ...listRest) {
    return request === 'vscode' ? vscodeStub : originalLoad.call(this, request, ...listRest);
};
