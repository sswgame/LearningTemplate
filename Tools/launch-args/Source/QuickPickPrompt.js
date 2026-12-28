'use strict';

/**
 * @file QuickPickPrompt.js
 * @brief 사용자에게 묻는 창(빠른 고르기 · 글 입력 · 알림)을 VS Code API 로 띄웁니다. 무엇을 묻고 답을 어떻게 쓰는지는 `LaunchArgumentPicker` 가 정합니다.
 * @details 흐름과 화면을 나눈 까닭: 흐름은 이 클래스 대신 대본대로 답하는 가짜로도 돌 수 있어야 합니다(통합 테스트는 창을 누르지 못한다).
 *          목록은 약속으로도 받습니다 — 파일을 걷는 동안 창은 "바쁨" 표시로 먼저 뜹니다.
 */

const vscode = require('vscode');

/** @brief 손으로 친 값을 받는 줄의 글입니다. */
const kTypedValueText = '입력한 값 쓰기';

/**
 * @brief 고르기 · 입력 창입니다. 메서드는 모두 취소하면 undefined 를 돌려줍니다.
 */
class QuickPickPrompt {
    /**
     * @brief 목록에서 하나를 고릅니다.
     * @param itemList `[{ label, description, detail, … }]` 또는 그 약속입니다. 고른 원소를 그대로 돌려줍니다.
     * @param params `{ title, placeholder, validateTypedValue, bTypedValueFirst }` — `validateTypedValue( 글 ) → 문제 글(빈 글이면 쓸 수 있음)` 을 주면
     *               목록에 없는 글을 쳐서 값으로 쓸 수 있고, 그때는 `{ value: 글, bTyped: true }` 가 든 원소를 돌려줍니다.
     *               Enter 는 첫 줄을 고릅니다: `bTypedValueFirst` 면 친 값이 첫 줄이고(숫자 `64` 가 후보 `640` 에 지지 않는다),
     *               아니면 친 글로 거른 후보가 먼저이고 친 값은 끝 줄입니다(`hub` 가 `HubWalk…` 를 고른다).
     */
    pickOne(itemList, params) {
        const quickPick = vscode.window.createQuickPick();
        quickPick.title = params.title;
        quickPick.placeholder = params.placeholder;
        quickPick.matchOnDescription = true;
        quickPick.matchOnDetail = true;
        let loadedList = [];
        const refreshItems = () => {
            const typedText = quickPick.value.trim();
            const bOfferTyped = params.validateTypedValue !== undefined && typedText !== '' && loadedList.some((item) => item.label === typedText) === false;
            if (bOfferTyped === false) {
                quickPick.items = loadedList;
                return;
            }
            const problem = params.validateTypedValue(typedText);
            const typedItem = { value: typedText, alwaysShow: true, bTyped: true, bInvalid: problem !== '' };
            // VS Code 는 이름이 친 글과 맞는 줄을 앞으로 올린다 — 끝에 둘 줄은 친 글을 이름이 아니라 설명에 싣는다. 틀린 값은 후보를 가리지 않게 늘 끝이다.
            if (params.bTypedValueFirst === true && problem === '')
                quickPick.items = [{ ...typedItem, label: typedText, description: kTypedValueText }].concat(loadedList);
            else
                quickPick.items = loadedList.concat([{ ...typedItem, label: problem === '' ? kTypedValueText : problem, description: typedText }]);
        };
        return this._showQuickPick(quickPick, itemList, (resolvedList) => {
            loadedList = resolvedList;
            refreshItems();
            quickPick.onDidChangeValue(refreshItems);
        }, () => {
            const picked = quickPick.selectedItems[0];
            return picked === undefined || picked.bInvalid === true ? null : picked;
        });
    }

    /**
     * @brief 목록에서 여럿을 고릅니다.
     * @param itemList `[{ label, description, bPicked, … }]` 또는 그 약속입니다. `bPicked` 인 원소는 골라진 채로 뜹니다.
     * @return 고른 원소의 배열입니다(하나도 안 골랐으면 빈 배열).
     */
    pickMany(itemList, params) {
        const quickPick = vscode.window.createQuickPick();
        quickPick.title = params.title;
        quickPick.placeholder = params.placeholder;
        quickPick.canSelectMany = true;
        quickPick.matchOnDescription = true;
        return this._showQuickPick(quickPick, itemList, (resolvedList) => {
            quickPick.items = resolvedList;
            quickPick.selectedItems = resolvedList.filter((item) => item.bPicked === true);
        }, () => Array.from(quickPick.selectedItems));
    }

    /** @brief 글 한 줄을 받습니다. `params` 는 `{ title, prompt, value, validateInput }`(VS Code `InputBoxOptions`)입니다. */
    inputText(params) {
        return vscode.window.showInputBox(params);
    }

    /** @brief 되돌릴 수 없는 일을 하기 전에 묻습니다. @return @p actionLabel 단추를 눌렀으면 true 입니다. */
    async confirm(text, actionLabel) {
        return (await vscode.window.showWarningMessage(text, { modal: true }, actionLabel)) === actionLabel;
    }

    /** @brief 알림 한 줄을 띄웁니다(기다리지 않는다). */
    showInformation(text) {
        void vscode.window.showInformationMessage(text);
    }

    /**
     * @brief 고르기 창을 띄우고 답을 기다립니다. 목록이 약속이면 풀릴 때까지 바쁨 표시입니다.
     * @param applyItems `(목록)` — 풀린 목록을 창에 넣습니다.
     * @param readAnswer `() → 답` — Enter 를 눌렀을 때의 답입니다. null 이면 창을 닫지 않습니다(틀린 값).
     */
    _showQuickPick(quickPick, itemList, applyItems, readAnswer) {
        return new Promise((resolve, reject) => {
            let answer;
            let failure = null;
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
            Promise.resolve(itemList).then((resolvedList) => {
                applyItems(resolvedList);
                quickPick.busy = false;
            }).catch((error) => {
                failure = error;
                quickPick.hide();
            });
        });
    }
}

module.exports = {
    QuickPickPrompt,
};
