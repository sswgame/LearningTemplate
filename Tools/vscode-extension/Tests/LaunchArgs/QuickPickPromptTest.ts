/**
 * @file QuickPickPromptTest.ts
 * @brief 묻는 창(`QuickPickPrompt`) 테스트입니다 — 친 값이 어느 줄에 서는가, 목록이 오기 전의 Enter 를 답으로 받지 않는가.
 */

import assert from 'node:assert/strict';
import { test } from 'node:test';

import { listQuickPick } from '../Common/VscodeStub';
import { QuickPickPrompt, ValuePickParams } from '../../Source/LaunchArgs/QuickPickPrompt';

/** @brief 약속 사슬이 다 돌 때까지 기다립니다. */
function settle(): Promise<void> {
    return new Promise((resolve) => setImmediate(resolve));
}

/** @brief 창 하나를 띄우고 @p typedText 를 친 뒤의 `{ quickPick, pending }` 입니다. */
async function openAndType(listLabel: string[], typedText: string, params: Partial<ValuePickParams>) {
    const pending = new QuickPickPrompt().pickValue(Promise.resolve(listLabel.map((label) => ({ label, value: label }))), { title: '', placeholder: '', validateTypedValue: () => '', ...params });
    const quickPick = listQuickPick[listQuickPick.length - 1];
    await settle();
    quickPick.type(typedText);
    return { quickPick, pending };
}

test('typed text goes last where the list is searched and first where it is the value', async () => {
    const searched = await openAndType(['HubWalk.xml', 'Fog.xml'], 'hub', { bTypedValueFirst: false });
    assert.deepEqual(searched.quickPick.items.map((item) => [item.label, item.description]), [['HubWalk.xml', undefined], ['Fog.xml', undefined], ['입력한 값 쓰기', 'hub']],
        'the typed text is not the label - VS Code would sort a matching label to the top');
    const typed = await openAndType(['800', '640'], '64', { bTypedValueFirst: true });
    assert.deepEqual(typed.quickPick.items.map((item) => item.label), ['64', '800', '640']);
    for (const opened of [searched, typed]) {
        opened.quickPick.selectedItems = [opened.quickPick.items.find((item) => item.bTyped)!];
        opened.quickPick.accept();
    }
    assert.equal((await searched.pending)!.value, 'hub');
    assert.equal((await typed.pending)!.value, '64');
});

test('invalid typed text never hides a candidate and is not taken; a listed value is not offered twice', async () => {
    const { quickPick, pending } = await openAndType(['800'], '8x', { bTypedValueFirst: true, validateTypedValue: () => 'not a number' });
    assert.deepEqual(quickPick.items.map((item) => item.label), ['800', 'not a number']);
    quickPick.selectedItems = [quickPick.items[1]];
    quickPick.accept();
    assert.equal(quickPick.bShown, true, 'the window stays open');
    quickPick.type('800');
    assert.deepEqual(quickPick.items.map((item) => item.label), ['800']);
    quickPick.hide();
    assert.equal(await pending, undefined);
});

test('Enter before the list has arrived is not an answer', async () => {
    type Item = { label: string; bPicked: boolean };
    let resolveList!: (listItem: Item[]) => void;
    const pending = new QuickPickPrompt().pickMany(new Promise<Item[]>((resolve) => {
        resolveList = resolve;
    }), { title: '', placeholder: '' });
    const quickPick = listQuickPick[listQuickPick.length - 1];
    quickPick.accept();
    assert.equal(quickPick.bShown, true, 'an empty answer would take the argument off the command line');
    resolveList([{ label: 'a', bPicked: true }, { label: 'b', bPicked: false }]);
    await settle();
    quickPick.accept();
    assert.deepEqual((await pending)!.map((item) => item.label), ['a']);
});
