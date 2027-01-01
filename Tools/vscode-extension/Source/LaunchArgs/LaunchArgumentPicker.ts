/**
 * @file LaunchArgumentPicker.ts
 * @brief 사용자에게 물어서 하는 명령의 흐름입니다 — 목록에서 항목 고르기(`launchArgs.pickEntry`) · 값을 파일에서 고르기(`launchArgs.pickValue`) ·
 *        프리셋 불러오기 · 저장 · 지우기(`launchArgs.loadPreset` · `savePreset` · `deletePreset`).
 * @details 묻는 창은 `prompt`(`QuickPickPrompt`, 테스트에서는 대본대로 답하는 가짜)가 띄우고, 목록과 의도는 `PickModel` 이 만들고,
 *          고른 것은 웹뷰와 같은 의도로 컨트롤러에 들어갑니다(`handleMessage`). vscode 를 모릅니다.
 */

import { ValueType } from './CatalogProfile';
import { CatalogEntry, kGeneralGroup } from './CatalogScanner';
import type { LaunchArgumentController, PickContext } from './LaunchArgumentController';
import * as LaunchArgumentUtil from './LaunchArgumentUtil';
import { EntryType } from './LaunchArgumentUtil';
import * as PickModel from './PickModel';
import type { PickItem, Prompt } from './QuickPickPrompt';
import * as RecentValue from './RecentValue';
import * as ValueSource from './ValueSource';

/** @brief 컨트롤러 가운데 묻는 명령이 쓰는 몫입니다. */
export type PickController = Pick<LaunchArgumentController, 'getPickContext' | 'getPresetList' | 'handleMessage' | 'loadPresetByName' | 'savePresetByName' | 'deletePresetByName'>;
/** @brief 값을 고를 항목입니다. */
interface EntryTarget { entryType: EntryType; name: string }

const kDeleteActionLabel = '지우기';

/** @brief 카탈로그에서 항목을 찾습니다. 없으면 null 입니다. */
function findEntry(pickContext: PickContext, entryType: EntryType, name: string): CatalogEntry | null {
    if (entryType === EntryType.GlobalVariable)
        return LaunchArgumentUtil.findGlobalVariable(pickContext.catalog, name, pickContext.params.mapCacheValue);
    return pickContext.catalog.listArgument.find((item) => item.name === name && item.group === kGeneralGroup) ?? null;
}

/** @brief 항목의 명령줄 글(`-gv_x` · `-scenario`)입니다. */
function makeEntryFlagText(pickContext: PickContext, entry: CatalogEntry): string {
    return LaunchArgumentUtil.makeFlagText('listSpelling' in entry ? entry.listSpelling[0] : entry.name, pickContext.params.commandLine);
}

/**
 * @brief 묻는 명령들입니다. 확장 하나에 하나입니다.
 */
export class LaunchArgumentPicker {
    constructor(private readonly _controller: PickController, private readonly _prompt: Prompt) {}

    /**
     * @brief 카탈로그 전체(배타 묶음 · 인자 · 전역 변수)에서 이름 · 설명으로 찾아 켜거나 값을 바꿉니다. Esc 를 누를 때까지 이어서 고릅니다.
     * @details 플래그는 고르면 켜지고 다시 고르면 꺼집니다. 값이 있는 항목은 값 고르기로 이어지고, 배타 묶음은 그 묶음의 인자를 묻습니다.
     */
    async pickEntry(): Promise<void> {
        for (;;) {
            const pickContext = this._controller.getPickContext();
            const picked = await this._prompt.pickOne(PickModel.makeEntryPickList(pickContext), {
                title: 'Launch Args — 인자 · 전역 변수',
                placeholder: '이름 · 설명으로 찾습니다. 고르면 켜거나 값을 바꾸고, Esc 로 끝냅니다',
            });
            if (picked === undefined)
                return;
            await this._editPickedEntry(pickContext, picked);
        }
    }

    /** @brief `pickEntry` 에서 고른 항목 하나를 고칩니다. */
    private async _editPickedEntry(pickContext: PickContext, picked: PickModel.EntryPick): Promise<void> {
        if (picked.entryType === EntryType.ExclusiveGroup) {
            const choice = await this._prompt.pickOne(PickModel.makeExclusiveChoicePickList(pickContext, picked.name), { title: `${picked.text} 고르기`, placeholder: '' });
            if (choice !== undefined)
                await this._controller.handleMessage({ type: 'setExclusiveChoice', groupId: picked.name, name: choice.name });
            return;
        }
        const entry = findEntry(pickContext, picked.entryType, picked.name);
        if (entry === null)
            return;
        if (picked.entryType === EntryType.Argument && entry.valueType === ValueType.Boolean) {
            await this._controller.handleMessage({ type: 'setArgument', name: entry.name, bEnabled: picked.bEnabled === false });
            return;
        }
        await this._pickValueOf(pickContext, picked.entryType, entry);
    }

    /**
     * @brief 항목의 값을 고릅니다 — 값 출처(프로필 `value_sources`)가 있으면 그 파일들에서, 없으면 열거자 · 기본값에서.
     * @details 인자 없이 부르면(명령 팔레트) 값 출처가 있는 항목 가운데 무엇을 고를지 먼저 묻습니다.
     * @param entryType 항목의 종류입니다(웹뷰 행의 "고르기" 단추가 준다). 웹뷰에서 오므로 형식을 확인합니다.
     * @param name 카탈로그 항목 이름입니다.
     */
    async pickValue(entryType?: unknown, name?: unknown): Promise<void> {
        const pickContext = this._controller.getPickContext();
        const target = typeof entryType === 'string' && typeof name === 'string' ? { entryType: entryType as EntryType, name } : await this._askValueSourceTarget(pickContext);
        if (target === undefined)
            return;
        const entry = findEntry(pickContext, target.entryType, target.name);
        if (entry === null) {
            this._prompt.showInformation(`Launch Args: ${target.name} 는 카탈로그에 없습니다.`);
            return;
        }
        await this._pickValueOf(pickContext, target.entryType, entry);
    }

    /**
     * @brief 프리셋을 지금 선택으로 불러옵니다. 이름 없이 부르면(명령 팔레트) 내 프리셋 · 공유 프리셋 목록에서 묻습니다.
     * @param name 프리셋 이름입니다(웹뷰의 "불러오기" 단추가 준다).
     * @param bShared 공유 프리셋(프로필 `presets`)이면 true 입니다.
     */
    async loadPreset(name?: unknown, bShared?: unknown): Promise<void> {
        let target: { name: string; bShared: boolean } | undefined = typeof name === 'string' ? { name, bShared: bShared === true } : undefined;
        if (target === undefined) {
            const listPreset = this._controller.getPresetList();
            if (listPreset.length === 0) {
                this._prompt.showInformation('Launch Args: 프리셋이 없습니다. "지금 인자를 프리셋으로 저장…" 으로 지금 고른 것을 두거나 프로필에 presets 를 적습니다.');
                return;
            }
            target = await this._prompt.pickOne(PickModel.makePresetPickList(listPreset), { title: 'Launch Args — 프리셋 불러오기', placeholder: '지금 고른 것을 이 프리셋으로 바꿉니다' });
            if (target === undefined)
                return;
        }
        if (this._controller.loadPresetByName(target.name, target.bShared) === false)
            this._prompt.showInformation(`Launch Args: 프리셋 "${target.name}" 이 없습니다.`);
    }

    /** @brief 지금 선택을 내 프리셋으로 둡니다. 이름 없이 부르면 묻습니다. 같은 이름은 덮어씁니다. */
    async savePreset(name?: unknown): Promise<void> {
        const presetName = typeof name === 'string' ? name : await this._prompt.inputText({
            title: 'Launch Args — 프리셋 저장',
            prompt: '지금 고른 것 전체(체크 · 값 · 사용자 인자 · 환경 변수)를 이 이름으로 둡니다. 같은 이름은 덮어씁니다',
            validateInput: (text) => (text.trim() === '' ? '이름을 적습니다' : undefined),
        });
        if (presetName !== undefined)
            await this._controller.savePresetByName(presetName);
    }

    /** @brief 확인을 받고 내 프리셋을 지웁니다. 이름 없이 부르면 목록에서 묻습니다. 공유 프리셋은 프로필 파일에서 지웁니다. */
    async deletePreset(name?: unknown): Promise<void> {
        let presetName = typeof name === 'string' ? name : undefined;
        if (presetName === undefined) {
            const listPreset = this._controller.getPresetList().filter((preset) => preset.bShared === false);
            if (listPreset.length === 0) {
                this._prompt.showInformation('Launch Args: 지울 내 프리셋이 없습니다.');
                return;
            }
            const picked = await this._prompt.pickOne(PickModel.makePresetPickList(listPreset), { title: 'Launch Args — 프리셋 지우기', placeholder: '' });
            if (picked === undefined)
                return;
            presetName = picked.name;
        }
        if (await this._prompt.confirm(`프리셋 "${presetName}" 을 지울까요?`, kDeleteActionLabel))
            await this._controller.deletePresetByName(presetName);
    }

    /** @brief 값 출처가 있는 항목 가운데 하나를 묻습니다. 하나뿐이면 묻지 않습니다. @return 없거나 취소하면 undefined 입니다. */
    private async _askValueSourceTarget(pickContext: PickContext): Promise<EntryTarget | undefined> {
        const listTarget: (EntryTarget & PickItem)[] = [];
        for (const valueSource of pickContext.profile.listValueSource) {
            const listNamed: EntryTarget[] = [
                ...valueSource.listArgument.map((name) => ({ entryType: EntryType.Argument, name })),
                ...valueSource.listGlobalVariable.map((name) => ({ entryType: EntryType.GlobalVariable, name })),
            ];
            for (const named of listNamed) {
                const entry = findEntry(pickContext, named.entryType, named.name);
                if (entry !== null)
                    listTarget.push({ ...named, label: makeEntryFlagText(pickContext, entry), description: valueSource.label, detail: entry.description });
            }
        }
        if (listTarget.length === 0) {
            this._prompt.showInformation('Launch Args: 프로필(launchArgs.catalog)에 값을 파일에서 고르는 항목(value_sources)이 없습니다.');
            return undefined;
        }
        if (listTarget.length === 1)
            return listTarget[0];
        return this._prompt.pickOne(listTarget, { title: 'Launch Args — 값을 고를 항목', placeholder: '값을 파일에서 고를 인자 · 전역 변수' });
    }

    /** @brief 항목 하나의 값을 묻고 선택에 넣습니다. */
    private async _pickValueOf(pickContext: PickContext, entryType: EntryType, entry: CatalogEntry): Promise<void> {
        const valueSource = ValueSource.findValueSource(pickContext.profile, entryType, entry.name);
        const selectionMap = entryType === EntryType.GlobalVariable ? pickContext.selection.mapGlobalVariable : pickContext.selection.mapArgument;
        const state = selectionMap.get(entry.name);
        const flagText = makeEntryFlagText(pickContext, entry);
        const candidates = valueSource === null ? Promise.resolve<string[]>([]) : ValueSource.collectValueCandidates(pickContext.workspaceRoot, valueSource);
        const sourceText = valueSource === null || valueSource.label === '' ? '' : `${valueSource.label} — `;

        let pick: PickModel.ValueChoice;
        if (valueSource !== null && valueSource.separator !== '') {
            const listCurrentValue = state === undefined ? [] : ValueSource.splitValueText(valueSource, state.value);
            const listPicked = await this._prompt.pickMany(candidates.then((listCandidate) => PickModel.makeMultiValuePickList(listCandidate, listCurrentValue)), {
                title: `${flagText} 값 고르기`,
                placeholder: `${sourceText}여럿을 고르면 "${valueSource.separator}" 로 이어 넘깁니다. 하나도 고르지 않으면 명령줄에서 뺍니다`,
            });
            if (listPicked === undefined)
                return;
            pick = listPicked.length === 0 ? { action: PickModel.PickAction.Disable, value: '' }
                : { action: PickModel.PickAction.Set, value: ValueSource.joinValueList(valueSource, listPicked.map((item) => item.value)) };
        } else {
            const listRecentValue = RecentValue.findRecentValues(pickContext.mapRecentValue, entryType, entry.name);
            const picked = await this._prompt.pickValue(candidates.then((listCandidate) => PickModel.makeValuePickList(entry, state, listRecentValue, listCandidate)), {
                title: `${flagText} 값 고르기`,
                placeholder: `${sourceText}${PickModel.canTypeValue(entry) ? '고르거나, 목록에 없는 값을 적고 Enter' : '고르기'}`,
                validateTypedValue: PickModel.canTypeValue(entry) ? (text: string) => PickModel.validateTypedValue(entry, text) : undefined,
                bTypedValueFirst: PickModel.isTypedValueFirst(entry, valueSource !== null),
            });
            if (picked === undefined)
                return;
            pick = 'bTyped' in picked ? { action: PickModel.PickAction.Set, value: picked.value } : picked;
        }
        await this._controller.handleMessage(PickModel.makeEntryEdit(entryType, entry.name, pick));
    }
}
