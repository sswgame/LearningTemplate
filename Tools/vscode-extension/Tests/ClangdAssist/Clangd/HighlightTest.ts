// 사용처 강조를 실제 clangd 로: 읽기 · 쓰기 구분, 명령 표의 고정 · 해제.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { marksAt } from '../../../Source/ClangdAssist/Highlight';
import { fakeUi } from '../FakeUi';
import { at, invoke, options, withProject } from './ClangdProject';

test('사용처 강조: 쓰는 곳과 읽는 곳을 나누고, 같은 심볼 위에서 다시 부르면 풀린다', options, async () => {
    const source = `int total( int count )
{
    int sum = 0;
    sum = count;
    sum += 2;
    return sum + count;
}
`;
    await withProject({ 'sum.cpp': source }, async ({ host, uri }) => {
        const marks = await marksAt(host, uri('sum.cpp'), at(source, 'sum = 0'));
        assert.deepEqual(marks.map(m => `${m.range.start.line}${m.write ? 'w' : 'r'}`), ['2r', '3w', '4w', '5r']);
        assert.deepEqual(await marksAt(host, uri('sum.cpp'), at(source, '2;')), []);

        const ui = fakeUi([]);
        const board = ui.pins(uri('sum.cpp'));
        assert.equal(await invoke('pinHighlight', host, uri('sum.cpp'), at(source, 'sum = 0'), ui), undefined);
        assert.equal(await invoke('pinHighlight', host, uri('sum.cpp'), at(source, 'count )'), ui), undefined);
        assert.deepEqual(board.all.map(p => [p.slot, p.marks.length]), [[0, 4], [1, 3]]);
        // 고정한 심볼의 다른 사용처에서 부르면 그 고정만 풀린다
        await invoke('pinHighlight', host, uri('sum.cpp'), at(source, 'sum + count'), ui);
        assert.deepEqual(board.all.map(p => p.slot), [1]);
        const nothing = await invoke('pinHighlight', host, uri('sum.cpp'), at(source, '2;'), ui);
        assert.match(nothing?.message ?? '', /강조할 심볼이 없습니다/);
        await invoke('clearHighlights', host, uri('sum.cpp'), at(source, 'return'), ui);
        assert.equal(board.all.length, 0);
    });
});
