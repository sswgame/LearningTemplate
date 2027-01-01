/**
 * @file Main.ts
 * @brief 사이드바 웹뷰 화면입니다. 의도만 확장으로 보내고, 확장이 보낸 화면 상태로 그립니다.
 * @details - 행(전역 변수 · 인자)은 카탈로그가 바뀔 때만 다시 만들고(`renderCatalog`), 나머지 갱신은 값 · 켜짐만 고칩니다
 *            (`applyState`). 그래서 글을 치는 칸의 포커스와 커서가 지켜집니다 — 포커스가 있는 칸의 값은 덮어쓰지 않습니다.
 *          - 탭 · 검색어 · 필터 · 접힌 묶음은 `vscode.setState` 에 둡니다(뷰를 닫았다 열어도 남는다).
 *          - 웹뷰는 모듈이 아닌 스크립트 하나로 읽습니다 — 확장의 형식만 `import()` 형식으로 가져오고 값은 가져오지 않습니다(플래그 글 · 처음 값 · 최근 값 키는 확장이 상태에 담아 보낸다).
 *          - 확인 창(`confirm`)은 웹뷰에서 뜨지 않으므로 지우기 확인은 확장이 띄웁니다.
 */
type ViewState = import('../Source/LaunchArgs/LaunchArgumentController').ViewState;
type Catalog = NonNullable<ViewState['catalog']>;
type VariableEntry = Catalog['listGlobalVariable'][number];
type ArgumentEntry = Catalog['listArgument'][number];
/** @brief 카탈로그에 없는 선택 항목입니다. */
type UnknownEntry = ViewState['listUnknownArgument'][number];
type Entry = VariableEntry | ArgumentEntry | UnknownEntry;
type ValueEditor = HTMLInputElement | HTMLSelectElement;
type ListItem = { bEnabled: boolean } & Record<string, unknown>;

interface EntryRow {
    type: 'globalVariable' | 'argument';
    element: HTMLElement;
    checkbox: HTMLInputElement;
    entry: Entry;
    /** 켜고 끄기만 하는 인자는 값 칸이 없다 */
    editor: ValueEditor | null;
    recentList: HTMLDataListElement | null;
    resetButton: HTMLButtonElement | null;
    noteElement: HTMLElement;
    bHiddenByContext: boolean;
}

interface GroupRow {
    type: 'group';
    element: HTMLElement;
    select: HTMLSelectElement;
    group: Catalog['listExclusiveGroup'][number];
}

interface ListRow {
    element: HTMLElement;
    checkbox: HTMLInputElement;
    listInput: { input: HTMLInputElement; field: string }[];
}

interface UiState {
    tab: string;
    search: string;
    bEnabledOnly: boolean;
    listHiddenTag: string[];
    groupBy: string;
    sort: string;
    listCollapsedGroup: string[];
}

/** @see https://code.visualstudio.com/api/extension-guides/webview#passing-messages-from-a-webview-to-an-extension */
declare function acquireVsCodeApi(): { postMessage(message: unknown): void; getState(): UiState | undefined; setState(state: UiState): void };

const vscodeApi = acquireVsCodeApi();

/** @brief 글을 치는 동안 의도를 보내기까지 기다리는 시간입니다. */
const kInputDelayMs = 200;
/** @brief 카탈로그에 없는 전역 변수 · 인자를 모으는 묶음 이름입니다. */
const kUnknownGroupKey = '\u0000unknown';

/** @brief id 로 요소를 찾습니다. */
function findElement<T extends HTMLElement = HTMLElement>(id: string): T {
    return document.getElementById(id) as T;
}

/** @brief 사용자가 지금 이 칸에 치고 있는지 묻습니다. 포커스가 웹뷰 밖(명령 팔레트)에 있으면 `activeElement` 로 남아 있어도 치는 중이 아닙니다. */
function isEditing(input: HTMLElement): boolean {
    return document.hasFocus() && document.activeElement === input;
}

const isVariable = (entry: Entry): entry is VariableEntry => 'typeName' in entry;
const isArgument = (entry: Entry): entry is ArgumentEntry => 'listSpelling' in entry;
/** @brief 카탈로그가 아는 항목인지입니다. 아니면 소스에서 사라졌거나 늦게 등록되는 것입니다. */
const isKnown = (entry: Entry): entry is VariableEntry | ArgumentEntry => isVariable(entry) || isArgument(entry);

/** @brief 요소를 만들고 클래스 · 글을 붙입니다. */
function createElement<K extends keyof HTMLElementTagNameMap>(tagName: K, className?: string, text?: string): HTMLElementTagNameMap[K] {
    const element = document.createElement(tagName);
    if (className !== undefined && className !== '')
        element.className = className;
    if (text !== undefined)
        element.textContent = text;
    return element;
}

/** @brief 확장으로 의도 하나를 보냅니다. */
function postIntent(type: string, payload: object): void {
    vscodeApi.postMessage({ type, ...payload });
}

/** @brief 확장의 명령(package.json `contributes.commands`)을 부릅니다. */
function postCommand(commandId: string, listArgument: unknown[]): void {
    vscodeApi.postMessage({ type: 'command', id: commandId, listArgument });
}

/**
 * @brief 화면 하나를 맡습니다.
 */
class LaunchArgumentView {
    /** @brief 마지막으로 받은 카탈로그입니다. */
    private _catalog: Catalog | null = null;
    /** @brief 마지막으로 받은 화면 상태입니다. */
    private _state: ViewState | null = null;
    /** @brief 지금 그린 카탈로그 번호입니다. */
    private _renderedCatalogVersion = -1;
    /** @brief 행 키(`gv:이름|변형` · `arg:이름`) → 행 기록입니다. */
    private readonly _mapRow = new Map<string, EntryRow | GroupRow>();
    /** @brief 행 키 → 미뤄 둔 값 보내기 타이머입니다. */
    private readonly _mapInputTimer = new Map<string, ReturnType<typeof setTimeout>>();
    /** @brief 사용자 인자 · 환경 변수 목록 요소 → 지금 그린 줄입니다. */
    private readonly _mapListRow = new Map<HTMLElement, ListRow[]>();
    /** @brief 탭 · 필터 · 접힌 묶음입니다. */
    private readonly _uiState: UiState = this._restoreUiState();

    /** @brief 고정 요소에 이벤트를 걸고 확장에 준비됐다고 알립니다. */
    initialize(): void {
        for (const tab of document.querySelectorAll<HTMLElement>('.tab'))
            tab.addEventListener('click', () => this._selectTab(tab.dataset.tab!));
        const searchInput = findElement<HTMLInputElement>('searchInput');
        const enabledOnlyToggle = findElement<HTMLInputElement>('enabledOnlyToggle');
        const groupBySelect = findElement<HTMLSelectElement>('groupBySelect');
        const sortSelect = findElement<HTMLSelectElement>('sortSelect');
        searchInput.value = this._uiState.search;
        enabledOnlyToggle.checked = this._uiState.bEnabledOnly;
        groupBySelect.value = this._uiState.groupBy;
        sortSelect.value = this._uiState.sort;
        sortSelect.addEventListener('change', () => {
            this._updateUiState({ sort: sortSelect.value });
            this._applySort(true);
        });
        searchInput.addEventListener('input', () => this._updateUiState({ search: searchInput.value }));
        enabledOnlyToggle.addEventListener('change', () => this._updateUiState({ bEnabledOnly: enabledOnlyToggle.checked }));
        groupBySelect.addEventListener('change', () => {
            this._updateUiState({ groupBy: groupBySelect.value });
            this._renderCatalog();
            this._applyState();
        });

        // 단추는 확장의 명령을 부른다 — `data-command` 에 명령 id 를 적으면 걸린다(명령 팔레트와 같은 명령).
        for (const button of document.querySelectorAll<HTMLButtonElement>('[data-command]'))
            button.addEventListener('click', () => postCommand(button.dataset.command!, []));

        const addCustom = () => {
            const input = findElement<HTMLInputElement>('customInput');
            if (input.value.trim() === '')
                return;
            postIntent('addCustomArgument', { text: input.value });
            input.value = '';
        };
        findElement('customAddButton').addEventListener('click', addCustom);
        findElement('customInput').addEventListener('keydown', (event) => {
            if (event.key === 'Enter')
                addCustom();
        });

        const addEnvironment = () => {
            const nameInput = findElement<HTMLInputElement>('environmentNameInput');
            const valueInput = findElement<HTMLInputElement>('environmentValueInput');
            if (nameInput.value.trim() === '')
                return;
            postIntent('addEnvironment', { name: nameInput.value, value: valueInput.value });
            nameInput.value = '';
            valueInput.value = '';
            nameInput.focus();
        };
        findElement('environmentAddButton').addEventListener('click', addEnvironment);
        findElement('environmentValueInput').addEventListener('keydown', (event) => {
            if (event.key === 'Enter')
                addEnvironment();
        });

        const savePreset = () => {
            const input = findElement<HTMLInputElement>('presetNameInput');
            if (input.value.trim() === '')
                return;
            postCommand('launchArgs.savePreset', [input.value]);
            input.value = '';
        };
        findElement('presetSaveButton').addEventListener('click', savePreset);
        findElement('presetNameInput').addEventListener('keydown', (event) => {
            if (event.key === 'Enter')
                savePreset();
        });

        window.addEventListener('message', (event) => this._onMessage(event.data));
        this._selectTab(this._uiState.tab);
        postIntent('ready', {});
    }

    /** @brief 확장이 보낸 메시지입니다. */
    private _onMessage(message: ViewState): void {
        if (message?.type !== 'state')
            return;
        this._state = message;
        if (message.catalog !== undefined && message.catalogVersion !== this._renderedCatalogVersion) {
            this._catalog = message.catalog;
            this._renderedCatalogVersion = message.catalogVersion;
            this._renderCatalog();
        }
        this._applyState();
    }

    /** @brief 저장된 화면 설정을 읽습니다. 없으면 기본값입니다. */
    private _restoreUiState(): UiState {
        return { tab: 'globalVariable', search: '', bEnabledOnly: false, listHiddenTag: [], groupBy: 'module', sort: 'nameAscending', listCollapsedGroup: [], ...vscodeApi.getState() };
    }

    /** @brief 화면 설정을 고치고 저장한 뒤 필터를 다시 적용합니다. */
    private _updateUiState(patch: Partial<UiState>): void {
        Object.assign(this._uiState, patch);
        vscodeApi.setState(this._uiState);
        this._applyFilter();
    }

    /** @brief 탭을 바꿉니다. 필터 줄은 목록 탭에서만 보입니다. */
    private _selectTab(tabName: string): void {
        for (const tab of document.querySelectorAll<HTMLElement>('.tab'))
            tab.classList.toggle('active', tab.dataset.tab === tabName);
        for (const page of document.querySelectorAll<HTMLElement>('.tab-page'))
            page.classList.toggle('active', page.dataset.page === tabName);
        findElement('filterBar').hidden = tabName !== 'globalVariable' && tabName !== 'argument';
        findElement('tagFilterLine').hidden = tabName !== 'globalVariable';
        this._uiState.tab = tabName;
        vscodeApi.setState(this._uiState);
    }

    // ------------------------------------------------------------------
    // 카탈로그 → 행 (카탈로그가 바뀔 때만)
    // ------------------------------------------------------------------

    /** @brief 전역 변수 · 인자 · 배타 묶음 행을 처음부터 만듭니다. */
    private _renderCatalog(): void {
        if (this._catalog === null)
            return;
        this._mapRow.clear();
        this._renderTagChipList(this._catalog);
        this._renderGlobalVariableList(this._catalog);
        this._renderExclusiveGroupList(this._catalog);
        this._renderArgumentList(this._catalog);
    }

    /** @brief 프로필의 분류(태그)마다 켜고 끄는 칩을 그립니다. 분류가 하나뿐이면 줄을 숨깁니다. */
    private _renderTagChipList(catalog: Catalog): void {
        const container = findElement('tagChipList');
        container.replaceChildren();
        const listTag = catalog.listTag.filter((item) => item.count > 0);
        findElement('tagFilterLine').classList.toggle('single', listTag.length < 2);
        for (const tagInfo of listTag) {
            const chip = createElement('button', 'tag-chip', tagInfo.label);
            chip.appendChild(createElement('span', 'count', ` ${tagInfo.count}`));
            chip.title = tagInfo.tag === '' ? '태그 없는 변수' : `태그 ${tagInfo.tag} — 누르면 숨기기 · 보이기`;
            chip.classList.toggle('on', this._uiState.listHiddenTag.includes(tagInfo.tag) === false);
            chip.addEventListener('click', () => {
                const bHidden = this._uiState.listHiddenTag.includes(tagInfo.tag);
                const listHiddenTag = this._uiState.listHiddenTag.filter((tag) => tag !== tagInfo.tag);
                if (bHidden === false)
                    listHiddenTag.push(tagInfo.tag);
                chip.classList.toggle('on', bHidden);
                this._updateUiState({ listHiddenTag });
            });
            container.appendChild(chip);
        }
    }

    /** @brief 태그의 표시 이름입니다(카탈로그 `listTag`, 없으면 태그 글). */
    private _makeTagLabel(tag: string): string {
        const tagInfo = this._catalog?.listTag.find((item) => item.tag === tag);
        if (tagInfo !== undefined)
            return tagInfo.label;
        return tag === '' ? '일반' : tag;
    }

    /** @brief 전역 변수를 모듈(과 변형) 또는 분류(태그) 묶음으로 나눠 그립니다(`묶기` 고르기). */
    private _renderGlobalVariableList(catalog: Catalog): void {
        const container = findElement('globalVariableList');
        container.replaceChildren();
        const bByTag = this._uiState.groupBy === 'tag';
        const bUngrouped = this._uiState.groupBy === 'none';
        const mapGroup = new Map<string, VariableEntry[]>();
        const listGroupOrder = bByTag ? catalog.listTag.map((item) => `\u0000tag/${item.tag}`) : [];
        for (const variable of catalog.listGlobalVariable) {
            let groupKey: string;
            if (bUngrouped)
                groupKey = '\u0000all';
            else if (bByTag)
                groupKey = `\u0000tag/${variable.tag}`;
            else
                groupKey = variable.variantName === '' ? variable.moduleName : `${variable.moduleName}/${variable.variantName}`;
            const listMember = mapGroup.get(groupKey);
            if (listMember === undefined)
                mapGroup.set(groupKey, [variable]);
            else
                listMember.push(variable);
        }
        const listGroupKey = bByTag ? listGroupOrder.filter((key) => mapGroup.has(key)).concat(Array.from(mapGroup.keys()).filter((key) => listGroupOrder.includes(key) === false)) : Array.from(mapGroup.keys()).sort();
        for (const groupKey of listGroupKey) {
            let groupLabel: string;
            if (bUngrouped)
                groupLabel = '전체';
            else if (bByTag)
                groupLabel = this._makeTagLabel(groupKey.slice('\u0000tag/'.length));
            else
                groupLabel = this._makeGroupLabel(groupKey);
            const body = this._appendGroup(container, groupKey, groupLabel);
            for (const variable of mapGroup.get(groupKey)!)
                body.appendChild(this._createEntryRow(`gv:${variable.name}|${variable.variantName}`, 'globalVariable', variable));
        }
        this._appendGroup(container, kUnknownGroupKey, '카탈로그에 없음 (소스에서 사라졌거나 늦게 등록되는 것)');
    }

    /** @brief 배타 묶음마다 고르기 칸 하나를 그립니다. */
    private _renderExclusiveGroupList(catalog: Catalog): void {
        const container = findElement('exclusiveGroupList');
        container.replaceChildren();
        for (const group of catalog.listExclusiveGroup) {
            const row = createElement('div', 'exclusive-row');
            const label = createElement('label', '', group.label);
            const select = createElement('select', 'input');
            select.appendChild(new Option(group.defaultLabel === '' ? '(지정 안 함)' : `(지정 안 함 — 기본 ${group.defaultLabel})`, ''));
            for (const argument of catalog.listArgument) {
                if (argument.group === group.id)
                    select.appendChild(new Option(`${argument.label}  (${argument.listFlagText[0]})`, argument.name));
            }
            select.addEventListener('change', () => postIntent('setExclusiveChoice', { groupId: group.id, name: select.value }));
            row.append(label, select);
            container.appendChild(row);
            this._mapRow.set(`group:${group.id}`, { type: 'group', element: row, select, group });
        }
    }

    /** @brief 배타 묶음에 들지 않은 인자를 그립니다. */
    private _renderArgumentList(catalog: Catalog): void {
        const container = findElement('argumentList');
        container.replaceChildren();
        const body = this._appendGroup(container, '\u0000argument', '인자');
        for (const argument of catalog.listArgument) {
            if (argument.group === '')
                body.appendChild(this._createEntryRow(`arg:${argument.name}`, 'argument', argument));
        }
        this._appendGroup(container, `${kUnknownGroupKey}/argument`, '카탈로그에 없음');
    }

    /** @brief 접을 수 있는 묶음을 붙이고 그 몸통을 돌려줍니다. */
    private _appendGroup(container: HTMLElement, groupKey: string, label: string): HTMLElement {
        const details = createElement('details', 'group');
        details.open = this._uiState.listCollapsedGroup.includes(groupKey) === false;
        details.dataset.groupKey = groupKey;
        const summary = createElement('summary', '', label);
        summary.appendChild(createElement('span', 'count'));
        details.appendChild(summary);
        const body = createElement('div', 'group-body');
        details.appendChild(body);
        details.addEventListener('toggle', () => {
            const listCollapsed = this._uiState.listCollapsedGroup.filter((key) => key !== groupKey);
            if (details.open === false)
                listCollapsed.push(groupKey);
            this._updateUiState({ listCollapsedGroup: listCollapsed });
        });
        container.appendChild(details);
        return body;
    }

    /** @brief 묶음 키(`모듈` · `모듈/변형`)를 화면 이름으로 바꿉니다. 프로필 `module.labels` 를 씁니다. */
    private _makeGroupLabel(groupKey: string): string {
        const mapLabel = this._state?.profile.mapModuleLabel ?? {};
        const listPart = groupKey.split('/');
        const moduleLabel = listPart[0] === '' ? '기타' : (mapLabel[listPart[0]] || listPart[0]);
        return listPart.length > 1 ? `${moduleLabel} · ${listPart[1]}` : moduleLabel;
    }

    /** @brief 그 항목의 값을 파일에서 고를 수 있는지(프로필 `value_sources`) 묻습니다. */
    private _hasValueSource(type: EntryRow['type'], name: string): boolean {
        if (this._state === null)
            return false;
        const { listValueSourceGlobalVariable, listValueSourceArgument } = this._state.profile;
        return (type === 'globalVariable' ? listValueSourceGlobalVariable : listValueSourceArgument).includes(name);
    }

    /** @brief 전역 변수 · 인자 행 하나를 만듭니다. */
    private _createEntryRow(rowKey: string, type: EntryRow['type'], entry: Entry): HTMLElement {
        const row = createElement('div', 'row');
        row.dataset.key = rowKey;
        const head = createElement('div', 'row-head');
        const checkbox = createElement('input');
        checkbox.type = 'checkbox';
        checkbox.title = '체크된 항목만 명령줄에 넘어갑니다 (값을 고치면 자동으로 체크됩니다)';
        const nameElement = createElement('span', 'row-name', isArgument(entry) ? entry.listFlagText[0] : entry.name);
        nameElement.title = entry.name;
        head.append(checkbox, nameElement);
        row.appendChild(head);

        const noteElement = createElement('div', 'row-note');
        noteElement.hidden = true;
        const record: EntryRow = { type, element: row, checkbox, entry, editor: null, recentList: null, resetButton: null, noteElement, bHiddenByContext: false };
        const intentType = type === 'globalVariable' ? 'setGlobalVariable' : 'setArgument';
        checkbox.addEventListener('change', () => postIntent(intentType, { name: entry.name, bEnabled: checkbox.checked }));

        // 켜고 끄기만 하는 인자(플래그)는 값 칸이 없다.
        const bFlagOnly = isArgument(entry) && entry.valueType === 'bool';
        if (bFlagOnly === false) {
            const editorRow = createElement('div', 'row-editor');
            const editor = this._createValueEditor(entry);
            record.editor = editor;
            const sendValue = (): void => {
                clearTimeout(this._mapInputTimer.get(rowKey));
                this._mapInputTimer.delete(rowKey);
                postIntent(intentType, { name: entry.name, value: editor.value });
            };
            editor.addEventListener('input', () => {
                clearTimeout(this._mapInputTimer.get(rowKey));
                this._mapInputTimer.set(rowKey, setTimeout(sendValue, kInputDelayMs));
            });
            editor.addEventListener('change', sendValue);
            editorRow.appendChild(editor);
            if (editor.tagName === 'INPUT') {
                // 최근에 넘긴 값을 글 칸의 제안 목록으로 보인다(확장이 실행 · 디버그 때 적는다).
                record.recentList = createElement('datalist');
                record.recentList.id = `recent:${rowKey}`;
                editor.setAttribute('list', record.recentList.id);
                editorRow.appendChild(record.recentList);
            }
            row.appendChild(editorRow);
            if (isKnown(entry)) {
                if (this._hasValueSource(type, entry.name)) {
                    const pickButton = createElement('button', 'icon-button', '고르기…');
                    pickButton.title = '값을 작업 폴더의 파일에서 고릅니다(프로필 value_sources)';
                    pickButton.addEventListener('click', () => postCommand('launchArgs.pickValue', [type, entry.name]));
                    editorRow.appendChild(pickButton);
                }
                record.resetButton = createElement('button', 'icon-button', '↺');
                record.resetButton.title = '기본값으로';
                record.resetButton.addEventListener('click', () => postIntent(type === 'globalVariable' ? 'resetGlobalVariable' : 'resetArgument', { name: entry.name }));
                editorRow.appendChild(record.resetButton);
            }
        }
        if (isKnown(entry)) {
            this._appendCatalogInfo(row, head, nameElement, entry, bFlagOnly);
        } else {
            const removeButton = createElement('button', 'icon-button', '지우기');
            removeButton.title = '선택에서 지웁니다';
            removeButton.addEventListener('click', () => postIntent(type === 'globalVariable' ? 'removeGlobalVariable' : 'removeArgument', { name: entry.name }));
            head.append(createElement('span', 'spacer'), removeButton);
        }
        row.appendChild(noteElement);
        this._mapRow.set(rowKey, record);
        return row;
    }

    /** @brief 카탈로그가 아는 것(소스 자리 · 형식 · 분류 · 기본값 · 설명)을 행에 붙입니다. */
    private _appendCatalogInfo(row: HTMLElement, head: HTMLElement, nameElement: HTMLElement, entry: VariableEntry | ArgumentEntry, bFlagOnly: boolean): void {
        nameElement.title = `${entry.name} — ${entry.relativePath}:${entry.lineNumber} 열기`;
        nameElement.addEventListener('click', () => postIntent('openLocation', { relativePath: entry.relativePath, lineNumber: entry.lineNumber }));
        head.appendChild(createElement('span', 'badge', isArgument(entry) ? entry.valueType : entry.typeName));
        if (isVariable(entry) && entry.tag !== '') {
            const tagBadge = createElement('span', 'badge tag', entry.tag);
            tagBadge.title = this._makeTagLabel(entry.tag);
            head.appendChild(tagBadge);
        }
        if (isArgument(entry) && entry.listFlagText.length > 1)
            nameElement.title += `\n철자: ${entry.listFlagText.join(' · ')}`;

        // 기본값은 설명 위 제 줄에 둔다 — 값 칸 옆의 작은 글은 찾기 어려웠다. 플래그는 "주지 않음" 이 기본이다.
        const defaultLine = createElement('div', 'row-default-line');
        defaultLine.appendChild(createElement('span', 'row-default-label', '기본값'));
        if (bFlagOnly)
            defaultLine.appendChild(createElement('span', 'row-default-value placeholder', '주지 않음'));
        else if (entry.defaultText === '')
            defaultLine.appendChild(createElement('span', 'row-default-value placeholder', '빈 글'));
        else
            defaultLine.appendChild(createElement('span', 'row-default-value', entry.defaultText));
        row.appendChild(defaultLine);
        if (entry.description !== '') {
            const description = createElement('div', 'row-description', entry.description);
            description.title = entry.description;
            row.appendChild(description);
        }
    }

    /** @brief 값 종류에 맞는 편집기(bool · enum 은 고르기, 나머지는 글 칸)를 만듭니다. */
    private _createValueEditor(entry: Entry): ValueEditor {
        const listOption = isVariable(entry) && entry.valueType === 'bool' ? ['true', 'false'] : isVariable(entry) && entry.valueType === 'enum' ? entry.listEnumerator : [];
        if (listOption.length > 0) {
            const select = createElement('select', 'input');
            for (const optionText of listOption)
                select.appendChild(new Option(optionText, optionText));
            return select;
        }
        const input = createElement('input', 'input');
        input.type = 'text';
        input.spellcheck = false;
        if (isKnown(entry)) {
            input.placeholder = entry.defaultText;
            if (entry.valueType === 'int' || entry.valueType === 'float')
                input.inputMode = entry.valueType === 'int' ? 'numeric' : 'decimal';
        }
        return input;
    }

    // ------------------------------------------------------------------
    // 화면 상태 → 값 · 켜짐 (매번)
    // ------------------------------------------------------------------

    /** @brief 받은 화면 상태를 행 · 머리글 · 목록에 반영합니다. */
    private _applyState(): void {
        const state = this._state;
        if (this._catalog === null || state === null)
            return;
        this._syncUnknownRows(state);
        const mapIssue = new Map<string, string>();
        for (const issue of state.commandLine.listIssue)
            mapIssue.set(issue.key, issue.message);

        for (const [rowKey, record] of this._mapRow) {
            if (record.type === 'group') {
                const choice = state.selection.exclusiveChoice[record.group.id];
                record.select.value = choice === undefined ? '' : choice;
                continue;
            }
            const selected = this._getSelected(state, record);
            const bEnabled = selected?.bEnabled === true;
            record.checkbox.checked = bEnabled;
            record.element.classList.toggle('enabled', bEnabled);
            const value = selected?.value ?? (isKnown(record.entry) ? record.entry.initialValue : '');
            if (record.editor !== null && isEditing(record.editor) === false && this._mapInputTimer.has(rowKey) === false) {
                if (record.editor instanceof HTMLSelectElement && Array.from(record.editor.options).some((option) => option.value === value) === false)
                    record.editor.appendChild(new Option(value, value));
                record.editor.value = value;
            }
            if (record.recentList !== null) {
                const listRecent = state.mapRecentValue[record.entry.recentKey] ?? [];
                const recentSignature = listRecent.join('\n');
                if (record.recentList.dataset.signature !== recentSignature) {
                    record.recentList.replaceChildren(...listRecent.map((recentValue) => new Option(recentValue, recentValue)));
                    record.recentList.dataset.signature = recentSignature;
                }
            }
            const issueKey = record.type === 'globalVariable' ? `gv:${record.entry.name}` : `arg:${record.entry.name}`;
            const issueText = bEnabled ? mapIssue.get(issueKey) : undefined;
            if (record.editor !== null)
                record.editor.classList.toggle('invalid', issueText !== undefined);
            if (record.resetButton !== null)
                record.resetButton.hidden = selected === undefined || (isKnown(record.entry) && selected.value === record.entry.defaultText);
            const note = record.type === 'globalVariable' ? state.mapNote[rowKey] : undefined;
            this._applyNote(record, issueText, note);
        }
        this._applyHeader(state);
        this._syncCustomList(state);
        this._syncEnvironmentList(state);
        this._syncPresetList(state);
        this._applyEmptyStates(state, this._catalog);
        this._applyFilter();
        this._applySort(false);
    }

    /** @brief 그 행의 지금 선택(값 · 켜짐)입니다. 고른 적이 없으면 undefined 입니다. */
    private _getSelected(state: ViewState, { type, entry }: EntryRow): ViewState['selection']['argument'][string] | undefined {
        return (type === 'globalVariable' ? state.selection.globalVariable : state.selection.argument)[entry.name];
    }

    /** @brief 행의 정렬 이름입니다. 인자는 화면에 보이는 철자, 전역 변수는 이름입니다. */
    private _makeSortName({ entry }: EntryRow): string {
        return (isArgument(entry) ? entry.listSpelling[0] : entry.name).toLowerCase();
    }

    /**
     * @brief 고른 정렬대로 묶음 안의 행 순서를 맞춥니다.
     * @param bForce 정렬을 바꾼 직후면 true 입니다. 아니면 글을 치는 칸이 든 묶음은 건너뜁니다(행이 옮겨져 포커스를 잃지 않게).
     */
    private _applySort(bForce: boolean): void {
        const state = this._state;
        if (this._catalog === null || state === null)
            return;
        const isEnabled = (record: EntryRow): boolean => this._getSelected(state, record)?.bEnabled === true;
        const compareByName = (left: EntryRow, right: EntryRow): number => this._makeSortName(left).localeCompare(this._makeSortName(right), undefined, { numeric: true });
        const compareBySource = (left: EntryRow, right: EntryRow): number => {
            if (isKnown(left.entry) === false || isKnown(right.entry) === false)
                return (Number(isKnown(right.entry)) - Number(isKnown(left.entry))) || compareByName(left, right);
            if (left.entry.relativePath !== right.entry.relativePath)
                return left.entry.relativePath < right.entry.relativePath ? -1 : 1;
            return left.entry.lineNumber - right.entry.lineNumber;
        };
        const mapCompare = new Map<string, (left: EntryRow, right: EntryRow) => number>([
            ['nameAscending', compareByName],
            ['nameDescending', (left, right) => compareByName(right, left)],
            ['enabledFirst', (left, right) => (Number(isEnabled(right)) - Number(isEnabled(left))) || compareByName(left, right)],
            ['source', compareBySource],
        ]);
        const compare = mapCompare.get(this._uiState.sort) ?? compareByName;
        const mapRecordByElement = new Map<Element, EntryRow>();
        for (const record of this._mapRow.values()) {
            if (record.type !== 'group')
                mapRecordByElement.set(record.element, record);
        }
        for (const body of document.querySelectorAll('.group-body')) {
            if (bForce === false && body.contains(document.activeElement))
                continue;
            const listRecord = Array.from(body.children).flatMap((element) => mapRecordByElement.get(element) ?? []);
            const listSorted = listRecord.slice().sort(compare);
            const bSameOrder = listSorted.every((record, index) => record === listRecord[index]);
            if (bSameOrder)
                continue;
            for (const record of listSorted)
                body.appendChild(record.element);
        }
    }

    /** @brief 행 아래 알림(값 오류가 먼저, 다음은 빌드 문맥 규칙)을 고칩니다. */
    private _applyNote(record: EntryRow, issueText: string | undefined, note: ViewState['mapNote'][string] | undefined): void {
        record.element.classList.toggle('unavailable', note?.level === 'unavailable');
        record.bHiddenByContext = note?.bHidden === true;
        if (issueText !== undefined) {
            record.noteElement.className = 'row-note unavailable';
            record.noteElement.textContent = `${issueText} — 명령줄에 넣지 않았습니다`;
            record.noteElement.hidden = false;
        } else if (note !== undefined) {
            record.noteElement.className = `row-note ${note.level}`;
            record.noteElement.textContent = note.text;
            record.noteElement.hidden = false;
        } else {
            record.noteElement.hidden = true;
        }
    }

    /** @brief 카탈로그에 없는 선택 항목의 행을 맞춥니다(더하고 · 지운다). */
    private _syncUnknownRows(state: ViewState): void {
        const listSpec: { type: EntryRow['type']; listEntry: UnknownEntry[]; prefix: string; suffix: string; groupKey: string }[] = [
            { type: 'globalVariable', listEntry: state.listUnknownGlobalVariable, prefix: 'gv:', suffix: '|', groupKey: kUnknownGroupKey },
            { type: 'argument', listEntry: state.listUnknownArgument, prefix: 'arg:', suffix: '', groupKey: `${kUnknownGroupKey}/argument` },
        ];
        for (const spec of listSpec) {
            const groupBody = document.querySelector(`details[data-group-key="${CSS.escape(spec.groupKey)}"] .group-body`);
            if (groupBody === null)
                continue;
            const uniqueWanted = new Set(spec.listEntry.map(({ name }) => `${spec.prefix}${name}${spec.suffix}`));
            for (const [rowKey, record] of Array.from(this._mapRow)) {
                if (record.type === spec.type && isKnown(record.entry) === false && uniqueWanted.has(rowKey) === false) {
                    record.element.remove();
                    this._mapRow.delete(rowKey);
                }
            }
            for (const entry of spec.listEntry) {
                const rowKey = `${spec.prefix}${entry.name}${spec.suffix}`;
                if (this._mapRow.has(rowKey) === false)
                    groupBody.appendChild(this._createEntryRow(rowKey, spec.type, entry));
            }
        }
    }

    /** @brief 머리글(빌드 문맥 · 알림 · 명령줄 · 문제 · 버튼)을 고칩니다. */
    private _applyHeader(state: ViewState): void {
        const contextLine = findElement('contextLine');
        contextLine.replaceChildren();
        const listPill: { text: string; bMuted: boolean }[] = [];
        if (state.profile.name !== '')
            listPill.push({ text: state.profile.name, bMuted: true });
        if (state.context.presetName !== '')
            listPill.push({ text: state.context.presetName, bMuted: false });
        for (const text of state.profile.listStatusText)
            listPill.push({ text, bMuted: false });
        if (state.context.launchTargetName !== '')
            listPill.push({ text: `대상 ${state.context.launchTargetName}`, bMuted: false });
        if (state.context.bCmakeToolsAvailable && state.context.bKnown === false)
            listPill.push({ text: '빌드 문맥 모름 — 구성(configure) 전', bMuted: true });
        for (const pill of listPill)
            contextLine.appendChild(createElement('span', pill.bMuted ? 'pill muted' : 'pill', pill.text));

        const bannerList = findElement('bannerList');
        bannerList.replaceChildren();
        for (const banner of state.listBanner)
            bannerList.appendChild(createElement('div', `banner ${banner.level}`, banner.text));

        const body = findElement('commandLineBody');
        body.replaceChildren();
        for (const text of state.commandLine.listArgument)
            body.appendChild(createElement('span', 'token', text));
        for (const item of state.commandLine.listEnvironment)
            body.appendChild(createElement('span', 'token', `${item.name}=${item.value}`)).title = '환경 변수';
        if (state.commandLine.listArgument.length === 0 && state.commandLine.listEnvironment.length === 0)
            body.appendChild(createElement('span', 'empty', '넘길 인자가 없습니다'));
        findElement('commandLineCount').textContent = `명령줄 ${state.commandLine.listArgument.length}개` + (state.commandLine.listEnvironment.length > 0 ? ` · 환경 ${state.commandLine.listEnvironment.length}개` : '');
        body.title = state.commandLine.shellText;

        const issueList = findElement('issueList');
        issueList.replaceChildren();
        for (const issue of state.commandLine.listIssue)
            issueList.appendChild(createElement('div', 'note error', `${issue.message} — 넣지 않음`));
        findElement('powerShellNote').hidden = state.bPowerShellSplit === false;

        for (const button of document.querySelectorAll<HTMLButtonElement>('[data-command]'))
            button.disabled = state.bInitialized === false;
    }

    /** @brief 카탈로그가 비었을 때 왜 비었는지 보입니다. */
    private _applyEmptyStates(state: ViewState, catalog: Catalog): void {
        const listPage = [
            { id: 'globalVariableList', count: catalog.listGlobalVariable.length, what: '전역 변수' },
            { id: 'argumentList', count: catalog.listArgument.length, what: '인자' },
        ];
        for (const page of listPage) {
            const container = findElement(page.id);
            let emptyElement = container.querySelector(':scope > .empty-state');
            if (page.count > 0 || state.bInitialized === false) {
                emptyElement?.remove();
                continue;
            }
            if (emptyElement === null) {
                emptyElement = createElement('div', 'empty-state');
                container.prepend(emptyElement);
            }
            emptyElement.textContent = state.profile.bHasCatalogSource
                ? `프로필이 가리키는 소스에서 ${page.what}를 찾지 못했습니다.`
                : `${page.what} 목록은 설정 launchArgs.catalog 의 프로필로 소스에서 읽습니다. 프로필이 없어도 "사용자 · 환경" 탭의 인자는 넘길 수 있습니다.`;
        }
    }

    /** @brief 검색어 · 필터로 행과 묶음을 보이거나 숨기고 개수를 고칩니다. */
    private _applyFilter(): void {
        const state = this._state;
        if (this._catalog === null || state === null)
            return;
        const searchText = this._uiState.search.trim().toLowerCase();
        const selection = state.selection;
        for (const record of this._mapRow.values()) {
            if (record.type === 'group')
                continue;
            const entry = record.entry;
            const bEnabled = this._getSelected(state, record)?.bEnabled === true;
            const haystack = [entry.name, isKnown(entry) ? entry.description : '', ...(isArgument(entry) ? entry.listSpelling : [])].join(' ').toLowerCase();
            const bSearchMiss = searchText !== '' && haystack.includes(searchText) === false;
            // 켜 둔 항목은 분류 필터로 숨기지 않는다 — 넘기고 있는 것이 보이지 않으면 안 된다.
            const bTagHidden = isVariable(entry) && this._uiState.listHiddenTag.includes(entry.tag);
            const bHidden = (record.bHiddenByContext && bEnabled === false)
                || bSearchMiss
                || (this._uiState.bEnabledOnly && bEnabled === false)
                || (bTagHidden && bEnabled === false);
            record.element.hidden = bHidden;
        }
        for (const details of document.querySelectorAll<HTMLDetailsElement>('details.group')) {
            const listRow = Array.from(details.querySelectorAll<HTMLElement>('.row'));
            const visibleCount = listRow.filter((row) => row.hidden === false).length;
            const enabledCount = listRow.filter((row) => row.classList.contains('enabled')).length;
            details.hidden = visibleCount === 0;
            details.querySelector('summary .count')!.textContent = `  체크 ${enabledCount} / ${listRow.length}`;
        }
        const countEnabled = (map: Record<string, { bEnabled: boolean }>): number => Object.values(map).filter((item) => item.bEnabled).length;
        findElement('globalVariableCount').textContent = String(countEnabled(selection.globalVariable) || '');
        const choiceCount = Object.keys(selection.exclusiveChoice).length;
        findElement('argumentCount').textContent = String(countEnabled(selection.argument) + choiceCount || '');
        const customCount = selection.listCustomArgument.filter((item) => item.bEnabled).length + selection.listEnvironment.filter((item) => item.bEnabled).length;
        findElement('customCount').textContent = String(customCount || '');
        findElement('presetCount').textContent = String(state.listPreset.length || '');
    }

    // ------------------------------------------------------------------
    // 사용자 인자 · 환경 변수 · 프리셋
    // ------------------------------------------------------------------

    /**
     * @brief 목록을 맞춥니다. 줄 수가 같으면 포커스 없는 칸의 값만 고치고, 다르면 다시 만듭니다.
     */
    private _syncList<T extends ListItem>(container: HTMLElement, listItem: readonly T[], makeRow: (item: T, index: number) => ListRow): void {
        const listRecord = this._mapListRow.get(container);
        if (listRecord === undefined || listRecord.length !== listItem.length) {
            const listNew = listItem.map(makeRow);
            this._mapListRow.set(container, listNew);
            container.replaceChildren(...listNew.map((record) => record.element));
            if (listItem.length === 0)
                container.appendChild(createElement('div', 'hint', '(없음)'));
            return;
        }
        for (const [index, record] of listRecord.entries()) {
            const item = listItem[index];
            record.checkbox.checked = item.bEnabled;
            for (const binding of record.listInput) {
                if (isEditing(binding.input) === false)
                    binding.input.value = String(item[binding.field]);
            }
        }
    }

    /** @brief 사용자 인자 목록입니다. */
    private _syncCustomList(state: ViewState): void {
        const listItem = state.selection.listCustomArgument;
        const container = findElement('customList');
        this._syncList(container, listItem, (item, index) => {
            const element = createElement('div', 'list-row');
            const checkbox = createElement('input');
            checkbox.type = 'checkbox';
            checkbox.checked = item.bEnabled;
            const input = createElement('input', 'input');
            input.value = item.text;
            input.spellcheck = false;
            const removeButton = createElement('button', 'icon-button', '×');
            removeButton.title = '지우기';
            checkbox.addEventListener('change', () => postIntent('setCustomArgument', { index, bEnabled: checkbox.checked }));
            input.addEventListener('change', () => postIntent('setCustomArgument', { index, text: input.value }));
            removeButton.addEventListener('click', () => postIntent('removeCustomArgument', { index }));
            element.append(checkbox, input, removeButton);
            return { element, checkbox, listInput: [{ input, field: 'text' }] };
        });
    }

    /** @brief 환경 변수 목록입니다. */
    private _syncEnvironmentList(state: ViewState): void {
        const listItem = state.selection.listEnvironment;
        const container = findElement('environmentList');
        this._syncList(container, listItem, (item, index) => {
            const element = createElement('div', 'list-row');
            const checkbox = createElement('input');
            checkbox.type = 'checkbox';
            checkbox.checked = item.bEnabled;
            const nameInput = createElement('input', 'input');
            nameInput.value = item.name;
            const valueInput = createElement('input', 'input');
            valueInput.value = item.value;
            const removeButton = createElement('button', 'icon-button', '×');
            removeButton.title = '지우기';
            checkbox.addEventListener('change', () => postIntent('setEnvironment', { index, bEnabled: checkbox.checked }));
            nameInput.addEventListener('change', () => postIntent('setEnvironment', { index, name: nameInput.value }));
            valueInput.addEventListener('change', () => postIntent('setEnvironment', { index, value: valueInput.value }));
            removeButton.addEventListener('click', () => postIntent('removeEnvironment', { index }));
            element.append(checkbox, nameInput, valueInput, removeButton);
            return { element, checkbox, listInput: [{ input: nameInput, field: 'name' }, { input: valueInput, field: 'value' }] };
        });
    }

    /** @brief 프리셋 목록입니다(입력 칸이 없어 매번 다시 만든다). */
    private _syncPresetList(state: ViewState): void {
        const container = findElement('presetList');
        container.replaceChildren();
        if (state.listPreset.length === 0) {
            container.appendChild(createElement('div', 'hint', '(저장된 프리셋 없음)'));
            return;
        }
        for (const preset of state.listPreset) {
            const row = createElement('div', 'preset-row');
            const head = createElement('div', 'preset-head');
            const name = createElement('span', 'preset-name', preset.name);
            name.title = preset.bShared ? preset.description : preset.createdAt;
            const loadButton = createElement('button', 'icon-button', '불러오기');
            loadButton.addEventListener('click', () => postCommand('launchArgs.loadPreset', [preset.name, preset.bShared]));
            head.append(name, createElement('span', 'badge', `${preset.argumentCount}`));
            if (preset.bShared) {
                // 공유 프리셋은 프로필 파일(저장소)에 있다 — 여기서는 불러오기만 한다.
                const sharedBadge = createElement('span', 'badge tag', '공유');
                sharedBadge.title = '프로필(launchArgs.catalog)의 presets — 저장소와 함께 갑니다';
                head.append(sharedBadge, createElement('span', 'spacer'), loadButton);
            } else {
                const overwriteButton = createElement('button', 'icon-button', '덮어쓰기');
                overwriteButton.title = '지금 선택으로 덮어씁니다';
                const deleteButton = createElement('button', 'icon-button', '지우기');
                overwriteButton.addEventListener('click', () => postCommand('launchArgs.savePreset', [preset.name]));
                deleteButton.addEventListener('click', () => postCommand('launchArgs.deletePreset', [preset.name]));
                head.append(createElement('span', 'spacer'), loadButton, overwriteButton, deleteButton);
            }
            row.append(head, createElement('div', 'preset-text', preset.shellText === '' ? '(인자 없음)' : preset.shellText));
            if (preset.bShared && preset.description !== '')
                row.appendChild(createElement('div', 'hint', preset.description));
            container.appendChild(row);
        }
    }
}

new LaunchArgumentView().initialize();
