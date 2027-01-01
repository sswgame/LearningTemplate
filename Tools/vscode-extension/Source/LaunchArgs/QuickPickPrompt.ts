/**
 * @file QuickPickPrompt.ts
 * @brief 사용자에게 묻는 창(빠른 고르기 · 글 입력 · 알림)을 VS Code API 로 띄웁니다. 무엇을 묻고 답을 어떻게 쓰는지는 `LaunchArgumentPicker` 가 정합니다.
 * @details 흐름과 화면을 나눈 까닭: 흐름은 이 클래스 대신 대본대로 답하는 가짜로도 돌 수 있어야 합니다(통합 테스트는 창을 누르지 못한다).
 *          목록은 약속으로도 받습니다 — 파일을 걷는 동안 창은 "바쁨" 표시로 먼저 뜹니다.
 */

import * as vscode from 'vscode';

/** @brief 손으로 친 값을 받는 줄의 글입니다. */
const kTypedValueText = '입력한 값 쓰기';

/** @brief 고르기 목록의 줄입니다(VS Code `QuickPickItem` 가운데 쓰는 몫). */
export interface PickItem { label: string; description?: string; detail?: string }
export interface PickParams { title: string; placeholder: string }
/** @brief 목록에 없는 글을 쳐서 쓴 값입니다. */
export interface TypedValue { value: string; bTyped: true }

export interface ValuePickParams extends PickParams {
    /** @brief 친 글의 문제입니다(빈 글이면 쓸 수 있다). 없으면 손으로 친 값을 받지 않습니다. */
    validateTypedValue?: (text: string) => string;
    /** @brief 친 값을 첫 줄에 둡니다. Enter 가 첫 줄을 고르므로, 숫자 `64` 가 후보 `640` 에 지지 않습니다. 아니면 친 글로 거른 후보가 먼저입니다(`hub` 가 `HubWalk…` 를 고른다). */
    bTypedValueFirst?: boolean;
}

/** @brief 묻는 창입니다. 고르기 · 입력은 취소하면 undefined 를 돌려줍니다. */
export interface Prompt {
    /** @brief 목록에서 하나를 고릅니다. 고른 원소를 그대로 돌려줍니다. */
    pickOne<T extends PickItem>(listItem: T[] | Promise<T[]>, params: PickParams): Promise<T | undefined>;
    /** @brief 목록에서 고르거나 손으로 친 값을 받습니다. */
    pickValue<T extends PickItem>(listItem: Promise<T[]>, params: ValuePickParams): Promise<T | TypedValue | undefined>;
    /** @brief 목록에서 여럿을 고릅니다. `bPicked` 인 원소는 골라진 채로 뜨고, 하나도 안 고르면 빈 배열입니다. */
    pickMany<T extends PickItem & { bPicked: boolean }>(listItem: Promise<T[]>, params: PickParams): Promise<T[] | undefined>;
    /** @brief 글 한 줄을 받습니다. */
    inputText(params: vscode.InputBoxOptions): Thenable<string | undefined>;
    /** @brief 되돌릴 수 없는 일을 하기 전에 묻습니다. @return @p actionLabel 단추를 눌렀으면 true 입니다. */
    confirm(text: string, actionLabel: string): Promise<boolean>;
    /** @brief 알림 한 줄을 띄웁니다(기다리지 않는다). */
    showInformation(text: string): void;
}

type TypedItem = PickItem & TypedValue & { alwaysShow: true; bInvalid: boolean };

export class QuickPickPrompt implements Prompt {
    pickOne<T extends PickItem>(listItem: T[] | Promise<T[]>, params: PickParams): Promise<T | undefined> {
        return this.pickValue(Promise.resolve(listItem), params) as Promise<T | undefined>;
    }

    pickValue<T extends PickItem>(listItem: Promise<T[]>, params: ValuePickParams): Promise<T | TypedValue | undefined> {
        const quickPick = vscode.window.createQuickPick<T | TypedItem>();
        quickPick.title = params.title;
        quickPick.placeholder = params.placeholder;
        quickPick.matchOnDescription = true;
        quickPick.matchOnDetail = true;
        let listLoaded: T[] = [];
        const refreshItems = (): void => {
            const typedText = quickPick.value.trim();
            if (params.validateTypedValue === undefined || typedText === '' || listLoaded.some((item) => item.label === typedText)) {
                quickPick.items = listLoaded;
                return;
            }
            const problem = params.validateTypedValue(typedText);
            const typedItem = { value: typedText, alwaysShow: true, bTyped: true, bInvalid: problem !== '' } as const;
            // VS Code 는 이름이 친 글과 맞는 줄을 앞으로 올린다 — 끝에 둘 줄은 친 글을 이름이 아니라 설명에 싣는다. 틀린 값은 후보를 가리지 않게 늘 끝이다.
            if (params.bTypedValueFirst === true && problem === '')
                quickPick.items = [{ ...typedItem, label: typedText, description: kTypedValueText }, ...listLoaded];
            else
                quickPick.items = [...listLoaded, { ...typedItem, label: problem === '' ? kTypedValueText : problem, description: typedText }];
        };
        return this._showQuickPick(quickPick, listItem, (listResolved) => {
            listLoaded = listResolved;
            refreshItems();
            quickPick.onDidChangeValue(refreshItems);
        }, () => {
            const picked: T | TypedItem | undefined = quickPick.selectedItems[0];
            return picked === undefined || ('bInvalid' in picked && picked.bInvalid) ? null : picked;
        });
    }

    pickMany<T extends PickItem & { bPicked: boolean }>(listItem: Promise<T[]>, params: PickParams): Promise<T[] | undefined> {
        const quickPick = vscode.window.createQuickPick<T>();
        quickPick.title = params.title;
        quickPick.placeholder = params.placeholder;
        quickPick.canSelectMany = true;
        quickPick.matchOnDescription = true;
        return this._showQuickPick(quickPick, listItem, (listResolved) => {
            quickPick.items = listResolved;
            quickPick.selectedItems = listResolved.filter((item) => item.bPicked);
        }, () => Array.from(quickPick.selectedItems));
    }

    inputText(params: vscode.InputBoxOptions): Thenable<string | undefined> {
        return vscode.window.showInputBox(params);
    }

    async confirm(text: string, actionLabel: string): Promise<boolean> {
        return (await vscode.window.showWarningMessage(text, { modal: true }, actionLabel)) === actionLabel;
    }

    showInformation(text: string): void {
        void vscode.window.showInformationMessage(text);
    }

    /**
     * @brief 고르기 창을 띄우고 답을 기다립니다. 목록이 풀릴 때까지 바쁨 표시입니다.
     * @param applyItems 풀린 목록을 창에 넣습니다.
     * @param readAnswer Enter 를 눌렀을 때의 답입니다. null 이면 창을 닫지 않습니다(틀린 값).
     */
    private _showQuickPick<T, Answer>(quickPick: vscode.QuickPick<vscode.QuickPickItem>, listItem: Promise<T[]>, applyItems: (listResolved: T[]) => void, readAnswer: () => Answer | null): Promise<Answer | undefined> {
        return new Promise((resolve, reject) => {
            let answer: Answer | undefined;
            let failure: Error | null = null;
            quickPick.onDidAccept(() => {
                if (quickPick.busy)
                    return;   // 목록이 아직 없다 — 여럿 고르기의 빈 답은 "명령줄에서 빼기" 라 받으면 안 된다
                const accepted = readAnswer();
                if (accepted === null)
                    return;
                answer = accepted;
                quickPick.hide();
            });
            quickPick.onDidHide(() => {
                quickPick.dispose();
                if (failure === null)
                    resolve(answer);
                else
                    reject(failure);
            });
            quickPick.busy = true;
            quickPick.show();
            listItem.then((listResolved) => {
                applyItems(listResolved);
                quickPick.busy = false;
            }).catch((error) => {
                failure = error;
                quickPick.hide();
            });
        });
    }
}
