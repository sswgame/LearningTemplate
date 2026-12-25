'use strict';

/**
 * @file VscodeStub.js
 * @brief 단위 테스트가 확장 호스트 없이 컨트롤러 · 묻는 창을 돌리게 하는 `vscode` 모듈 대역입니다. 이 확장이 쓰는 API 만 흉내 냅니다.
 * @details 이 파일을 먼저 require 하면 그 뒤의 `require('vscode')` 가 이 대역을 받습니다(테스트 파일마다 프로세스가 따로라 새지 않는다).
 *          진짜 VS Code 의 동작(목록 거르기 · 설정 파일 쓰기)은 통합 테스트(`Integration/Runner.js`)가 봅니다.
 */

const Module = require('module');
const path = require('path');

class EventEmitter {
    constructor() {
        this._uniqueListener = new Set();
        this.event = (listener) => {
            this._uniqueListener.add(listener);
            return { dispose: () => this._uniqueListener.delete(listener) };
        };
    }

    fire(value) {
        for (const listener of Array.from(this._uniqueListener))
            listener(value);
    }

    dispose() {
        this._uniqueListener.clear();
    }
}

/** @brief 고르기 창 대역입니다. 테스트가 `type` · `accept` 로 사용자를 흉내 냅니다. 목록은 거르지 않습니다. */
class StubQuickPick {
    constructor() {
        this.value = '';
        this.items = [];
        this.selectedItems = [];
        this.busy = false;
        this.bShown = false;
        this._acceptEmitter = new EventEmitter();
        this._hideEmitter = new EventEmitter();
        this._valueEmitter = new EventEmitter();
        this.onDidAccept = this._acceptEmitter.event;
        this.onDidHide = this._hideEmitter.event;
        this.onDidChangeValue = this._valueEmitter.event;
    }

    show() {
        this.bShown = true;
    }

    hide() {
        this.bShown = false;
        this._hideEmitter.fire();
    }

    dispose() {
    }

    type(text) {
        this.value = text;
        this._valueEmitter.fire(text);
    }

    accept() {
        this._acceptEmitter.fire();
    }
}

/** @brief 설정 값입니다(`구역.이름` → 값). 테스트가 읽고 씁니다. */
const mapSetting = new Map();
/** @brief 지금까지 뜬 고르기 창입니다. */
const listQuickPick = [];
const debugSessionEmitter = new EventEmitter();
const configurationEmitter = new EventEmitter();
const makeSilentEvent = () => ({ dispose() {} });
const makeUri = (fsPath) => ({ fsPath, scheme: 'file', toString: () => fsPath });

const vscodeStub = {
    EventEmitter,
    RelativePattern: class {},
    ConfigurationTarget: { Workspace: 2, WorkspaceFolder: 3 },
    Uri: { file: makeUri, joinPath: (uri, ...listPart) => makeUri(path.join(uri.fsPath, ...listPart)) },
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
        createFileSystemWatcher: () => ({ onDidChange: makeSilentEvent, onDidCreate: makeSilentEvent, onDidDelete: makeSilentEvent, dispose() {} }),
        getConfiguration: (section) => ({
            get: (key) => mapSetting.get(`${section}.${key}`),
            inspect: (key) => ({ workspaceValue: mapSetting.get(`${section}.${key}`) }),
            async update(key, value) {
                mapSetting.set(`${section}.${key}`, value);
            },
        }),
    },
};

const originalLoad = Module._load;
Module._load = function loadWithStub(request, ...listRest) {
    return request === 'vscode' ? vscodeStub : originalLoad.call(this, request, ...listRest);
};

module.exports = {
    mapSetting,
    listQuickPick,
    debugSessionEmitter,
    configurationEmitter,
    makeUri,
};
