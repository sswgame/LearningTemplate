'use strict';

/**
 * @file QuickPickPrompt.js
 * @brief 사용자에게 묻는 창(빠른 고르기 · 글 입력 · 알림)을 VS Code API 로 띄웁니다. 무엇을 묻고 답을 어떻게 쓰는지는 `LaunchArgumentPicker` 가 정합니다.
 * @details 흐름과 화면을 나눈 까닭: 흐름은 이 클래스 대신 대본대로 답하는 가짜로도 돌 수 있어야 합니다(통합 테스트는 창을 누르지 못한다).
 *          목록은 약속으로도 받습니다 — 파일을 걷는 동안 창은 "바쁨" 표시로 먼저 뜹니다.
 */

const vscode = require('vscode');

/** @brief 손으로 친 값을 받는 항목의 설명 글입니다. */
const kTypedValueText = '입력한 값 쓰기';

/**
 * @brief 고르기 · 입력 창입니다. 메서드는 모두 취소하면 undefined 를 돌려줍니다.
 */
class QuickPickPrompt {
    /**
     * @brief 목록에서 하나를 고릅니다.
     * @param listItem `[{ label, description, detail, … }]` 또는 그 약속입니다. 고른 원소를 그대로 돌려줍니다.
     * @param params `{ title, placeholder, validateTypedValue }` — `validateTypedValue( 글 ) → 문제 글(빈 글이면 쓸 수 있음)` 을 주면
     *               목록에 없는 글을 쳐서 값으로 쓸 수 있고, 그때는 `{ label: 글, bTyped: true }` 를 돌려줍니다.
     */
    pickOne(listItem, params) {
        const quickPick = vscode.window.createQuickPick();
        quickPick.title = params.title;
        quickPick.placeholder = params.placeholder;
        quickPick.matchOnDescription = true;
        quickPick.matchOnDetail = true;
        let listLoaded = [];
        const refreshItems = () => {
            const typedText = quickPick.value.trim();
            const bOfferTyped = params.validateTypedValue !== undefined && typedText !== '' && listLoaded.some((item) => item.label === typedText) === false;
            if (bOfferTyped === false) {
                quickPick.items = listLoaded;
                return;
            }
            const problem = params.validateTypedValue(typedText);
            quickPick.items = [{ label: typedText, description: problem === '' ? kTypedValueText : problem, alwaysShow: true, bTyped: true, bInvalid: problem !== '' }].concat(listLoaded);
        };
        return this._showQuickPick(quickPick, listItem, (listResolved) => {
            listLoaded = listResolved;
            refreshItems();
            quickPick.onDidChangeValue(refreshItems);
        }, () => {
            const picked = quickPick.selectedItems[0];
            return picked === undefined || picked.bInvalid === true ? null : picked;
        });
    }

    /**
     * @brief 목록에서 여럿을 고릅니다.
     * @param listItem `[{ label, description, bPicked, … }]` 또는 그 약속입니다. `bPicked` 인 원소는 골라진 채로 뜹니다.
     * @return 고른 원소의 배열입니다(하나도 안 골랐으면 빈 배열).
     */
    pickMany(listItem, params) {
        const quickPick = vscode.window.createQuickPick();
        quickPick.title = params.title;
        quickPick.placeholder = params.placeholder;
        quickPick.canSelectMany = true;
        quickPick.matchOnDescription = true;
        return this._showQuickPick(quickPick, listItem, (listResolved) => {
            quickPick.items = listResolved;
            quickPick.selectedItems = listResolved.filter((item) => item.bPicked === true);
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
    _showQuickPick(quickPick, listItem, applyItems, readAnswer) {
        return new Promise((resolve, reject) => {
            let answer;
            let failure = null;
            quickPick.onDidAccept(() => {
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
            Promise.resolve(listItem).then((listResolved) => {
                applyItems(listResolved);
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
