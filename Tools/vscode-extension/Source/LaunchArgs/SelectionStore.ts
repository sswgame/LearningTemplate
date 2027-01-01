/**
 * @file SelectionStore.ts
 * @brief 꺼 둔 항목의 값 · 사용자 인자 순서 · 프리셋 · 최근 값을 `.vscode/launchArgs.json` 에 둡니다.
 * @details CMake Tools 설정(`cmake.debugConfig.args`)에는 **켜진 것만** 들어가므로, 껐다 켤 때 복원할 값과 프리셋 · 최근 값은 여기 둡니다.
 *          `.vscode/*` 는 `.gitignore` 로 빠져 있어 PC 마다 따로입니다. JSON 키는 저장소 규칙대로 snake_case 입니다.
 *          읽지 못한 파일은 덮어쓰지 않고 `.bad-<시각>.json` 으로 옮겨 두고 알립니다(프리셋을 조용히 잃지 않게).
 *          vscode 를 모르는 순수 모듈입니다.
 */

import * as fs from 'fs';
import * as path from 'path';

import { isPlainObject, replaceFile } from '../Common/JSONFile';
import type { Catalog } from './CatalogScanner';
import * as LaunchArgumentUtil from './LaunchArgumentUtil';
import type { CommandLineParams, Selection } from './LaunchArgumentUtil';
import * as RecentValue from './RecentValue';
import type { RecentValueMap } from './RecentValue';

export interface Preset { name: string; createdAt: string; selection: Selection }

/** @brief 저장소 루트 기준 상태 파일 경로입니다. */
export const kStateRelativePath = '.vscode/launchArgs.json';
/** @brief 상태 파일 형식 판입니다. 형식을 바꾸면 올리고, 다른 판은 읽지 않습니다(옛 형식 리더를 두지 않는다). */
const kFormatVersion = 0;
/** @brief 프리셋 최대 수입니다. 넘으면 가장 오래된 것부터 지웁니다. */
const kMaxPresetCount = 50;

/** @brief JSON 칸을 글로 읽습니다. 없으면 빈 글입니다. */
function readText(value: unknown): string {
    return value === undefined ? '' : String(value);
}

/** @brief 선택을 JSON 객체(snake_case)로 바꿉니다. */
function makeSelectionJson(selection: Selection): Record<string, unknown> {
    const globalVariable = Object.fromEntries(Array.from(selection.mapGlobalVariable, ([name, state]) => [name, { enabled: state.bEnabled, value: state.value }]));
    const argument = Object.fromEntries(Array.from(selection.mapArgument, ([name, state]) => [name, { enabled: state.bEnabled, value: state.value, spelling: state.spelling ?? '' }]));
    return {
        global_variable: globalVariable,
        argument,
        exclusive_choice: Object.fromEntries(selection.mapExclusiveChoice),
        custom_argument: selection.listCustomArgument.map((item) => ({ text: item.text, enabled: item.bEnabled })),
        environment: selection.listEnvironment.map((item) => ({ name: item.name, value: item.value, enabled: item.bEnabled })),
    };
}

/** @brief JSON 객체를 선택으로 읽습니다. 모양이 틀린 칸은 건너뜁니다. */
function readSelectionJson(json: unknown): Selection {
    const selection = LaunchArgumentUtil.makeEmptySelection();
    if (!isPlainObject(json))
        return selection;
    if (isPlainObject(json.global_variable)) {
        for (const [name, state] of Object.entries(json.global_variable)) {
            if (isPlainObject(state))
                selection.mapGlobalVariable.set(name, { bEnabled: state.enabled === true, value: readText(state.value) });
        }
    }
    if (isPlainObject(json.argument)) {
        for (const [name, state] of Object.entries(json.argument)) {
            if (isPlainObject(state))
                selection.mapArgument.set(name, { bEnabled: state.enabled === true, value: readText(state.value), spelling: readText(state.spelling) });
        }
    }
    if (isPlainObject(json.exclusive_choice)) {
        for (const [groupId, argumentName] of Object.entries(json.exclusive_choice)) {
            if (typeof argumentName === 'string' && argumentName !== '')
                selection.mapExclusiveChoice.set(groupId, argumentName);
        }
    }
    if (Array.isArray(json.custom_argument)) {
        for (const item of json.custom_argument) {
            if (isPlainObject(item) && typeof item.text === 'string')
                selection.listCustomArgument.push({ text: item.text, bEnabled: item.enabled === true });
        }
    }
    if (Array.isArray(json.environment)) {
        for (const item of json.environment) {
            if (isPlainObject(item) && typeof item.name === 'string')
                selection.listEnvironment.push({ name: item.name, value: readText(item.value), bEnabled: item.enabled === true });
        }
    }
    return selection;
}

/**
 * @brief 상태 파일 하나를 읽고 씁니다. 프리셋 목록도 여기서 고칩니다.
 */
export class SelectionStore {
    /** @brief 상태 파일 절대 경로입니다. */
    private _filePath: string;
    /** @brief 마지막으로 읽거나 쓴 선택입니다. */
    private _selection: Selection = LaunchArgumentUtil.makeEmptySelection();
    /** @brief 프리셋 목록입니다(만든 순서). */
    private _listPreset: Preset[] = [];
    /** @brief 항목마다 최근에 넘긴 값입니다(`RecentValue` 의 표). */
    private _mapRecentValue: RecentValueMap = new Map();

    /** @param workspaceRoot 엔진 저장소 루트(절대 경로)입니다. */
    constructor(workspaceRoot: string) {
        this._filePath = path.join(workspaceRoot, ...kStateRelativePath.split('/'));
    }

    /**
     * @brief 파일을 읽습니다. 없으면 빈 상태입니다.
     * @return 알릴 문제 글(빈 글이면 문제 없음)입니다. 읽지 못한 파일은 옆으로 옮겨 두고 그 경로를 알립니다.
     */
    async load(): Promise<string> {
        let text: string;
        try {
            text = await fs.promises.readFile(this._filePath, 'utf8');
        } catch (error) {
            if (error.code === 'ENOENT')
                return '';
            return `${this._filePath} 을(를) 읽지 못했습니다: ${error.message}`;
        }

        let json: unknown = null;
        let problem = `format_version 이 ${kFormatVersion} 이 아닙니다`;
        try {
            json = JSON.parse(text);
        } catch (error) {
            problem = error.message;
        }
        if (!isPlainObject(json) || json.format_version !== kFormatVersion) {
            const backupPath = this._filePath.replace(/\.json$/, `.bad-${Date.now()}.json`);
            await fs.promises.rename(this._filePath, backupPath).catch(() => {});
            return `${kStateRelativePath} 을(를) 읽지 못해(${problem}) ${path.basename(backupPath)} 로 옮겨 두고 빈 상태로 시작했습니다`;
        }

        this._selection = readSelectionJson(json.selection);
        this._listPreset = [];
        if (Array.isArray(json.preset)) {
            for (const item of json.preset) {
                if (isPlainObject(item) && typeof item.name === 'string' && item.name.trim() !== '')
                    this._listPreset.push({ name: item.name, createdAt: readText(item.created_at), selection: readSelectionJson(item.selection) });
            }
        }
        this._mapRecentValue = new Map();
        if (isPlainObject(json.recent_value)) {
            for (const [key, listValue] of Object.entries(json.recent_value)) {
                if (Array.isArray(listValue))
                    this._mapRecentValue.set(key, listValue.filter((value) => typeof value === 'string').slice(0, RecentValue.kMaxRecentValueCount));
            }
        }
        return '';
    }

    /** @brief 지금 선택을 파일에 씁니다. */
    async save(selection: Selection): Promise<void> {
        this._selection = LaunchArgumentUtil.cloneSelection(selection);
        const json = {
            format_version: kFormatVersion,
            selection: makeSelectionJson(this._selection),
            preset: this._listPreset.map((preset) => ({ name: preset.name, created_at: preset.createdAt, selection: makeSelectionJson(preset.selection) })),
            recent_value: Object.fromEntries(this._mapRecentValue),
        };
        await replaceFile(this._filePath, `${JSON.stringify(json, null, 4)}\n`, fs.promises);
    }

    /** @brief 상태 파일을 지우고 빈 상태로 돌아갑니다. */
    async deleteFile(): Promise<void> {
        await fs.promises.rm(this._filePath, { force: true });
        this._selection = LaunchArgumentUtil.makeEmptySelection();
        this._listPreset = [];
        this._mapRecentValue = new Map();
    }

    /**
     * @brief 지금 넘어가는 값을 최근 값으로 적습니다(실행 · 디버그를 시작할 때). 파일에는 다음 `save` 가 씁니다.
     * @return 표가 바뀌었으면 true 입니다.
     */
    recordRecentValues(catalog: Catalog, selection: Selection, params: CommandLineParams): boolean {
        return RecentValue.recordRecentValues(this._mapRecentValue, catalog, selection, params);
    }

    /** @brief 최근 값 표의 사본입니다(키 → 값 글 배열, 앞이 최근). */
    getRecentValueMap(): RecentValueMap {
        return new Map(Array.from(this._mapRecentValue, ([key, listValue]) => [key, listValue.slice()]));
    }

    /** @brief 마지막으로 읽거나 쓴 선택의 사본입니다. */
    getSelection(): Selection {
        return LaunchArgumentUtil.cloneSelection(this._selection);
    }

    /** @brief 프리셋 목록(이름 · 만든 시각 · 사본)입니다. */
    getPresetList(): Preset[] {
        return this._listPreset.map((preset) => ({ name: preset.name, createdAt: preset.createdAt, selection: LaunchArgumentUtil.cloneSelection(preset.selection) }));
    }

    /** @brief 이름으로 프리셋을 찾습니다. 없으면 null 입니다. */
    findPreset(name: string): Selection | null {
        const preset = this._listPreset.find((item) => item.name === name);
        return preset === undefined ? null : LaunchArgumentUtil.cloneSelection(preset.selection);
    }

    /** @brief 프리셋을 더하거나 같은 이름을 덮어씁니다. 파일에는 다음 `save` 가 씁니다. */
    putPreset(name: string, selection: Selection): void {
        const trimmed = name.trim();
        const preset = { name: trimmed, createdAt: new Date().toISOString(), selection: LaunchArgumentUtil.cloneSelection(selection) };
        const existingIndex = this._listPreset.findIndex((item) => item.name === trimmed);
        if (0 <= existingIndex)
            this._listPreset[existingIndex] = preset;
        else
            this._listPreset.push(preset);
        while (kMaxPresetCount < this._listPreset.length)
            this._listPreset.shift();
    }

    /** @brief 프리셋을 지웁니다. @return 지웠으면 true 입니다. */
    removePreset(name: string): boolean {
        const beforeCount = this._listPreset.length;
        this._listPreset = this._listPreset.filter((item) => item.name !== name);
        return this._listPreset.length !== beforeCount;
    }
}
