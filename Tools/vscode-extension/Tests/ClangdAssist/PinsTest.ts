import { test } from 'node:test';
import assert from 'node:assert/strict';
import { Mark, PinBoard, shiftPosition, TextChange } from '../../Source/ClangdAssist/Pins';

const at = (line: number, character: number): { line: number; character: number } => ({ line, character });
const change = (fromLine: number, from: number, toLine: number, to: number, text: string): TextChange =>
    ({ range: { start: at(fromLine, from), end: at(toLine, to) }, text });
const mark = (line: number, from: number, to: number, write = false): Mark => ({ range: { start: at(line, from), end: at(line, to) }, write });
const spans = (marks: readonly Mark[]): string[] => marks.map(m => `${m.range.start.line}:${m.range.start.character}-${m.range.end.character}`);

test('위치 옮기기: 앞의 편집만 밀고, 지워진 구간 안은 시작으로 모인다', () => {
    const p = at(5, 10);
    assert.deepEqual(shiftPosition(p, change(5, 12, 5, 14, 'xx'), 'right'), p, '뒤의 편집');
    assert.deepEqual(shiftPosition(p, change(5, 2, 5, 2, 'abc'), 'right'), at(5, 13), '같은 줄 앞에 넣기');
    assert.deepEqual(shiftPosition(p, change(5, 2, 5, 6, ''), 'right'), at(5, 6), '같은 줄 앞을 지우기');
    assert.deepEqual(shiftPosition(p, change(2, 0, 2, 0, 'a\nb\n'), 'right'), at(7, 10), '윗줄에 두 줄 넣기');
    assert.deepEqual(shiftPosition(p, change(3, 4, 5, 6, 'x'), 'right'), at(3, 9), '윗줄부터 이 줄 앞까지를 한 글자로');
    assert.deepEqual(shiftPosition(p, change(5, 4, 5, 4, 'if (\n    '), 'right'), at(6, 10), '앞에서 줄을 나누기');
    assert.deepEqual(shiftPosition(p, change(5, 8, 5, 12, ''), 'right'), at(5, 8), '지워진 구간 안');
    // 넣은 자리와 같은 위치: 시작은 밀리고 끝은 그대로(강조가 넓어지지 않는다)
    assert.deepEqual(shiftPosition(p, change(5, 10, 5, 10, 'ab'), 'right'), at(5, 12));
    assert.deepEqual(shiftPosition(p, change(5, 10, 5, 10, 'ab'), 'left'), p);
});

test('고정: 빈 색 칸을 쓰고, 고정한 심볼 위에서는 풀고, 칸이 차면 가장 오래된 것을 푼다', () => {
    const board = new PinBoard(2);
    const first = board.pin(at(3, 6), [mark(1, 4, 9), mark(3, 4, 9, true)]);
    assert.deepEqual([first.color, first.anchor], [0, at(3, 4)], '다시 물을 자리는 그 강조의 시작');
    assert.equal(board.pin(at(8, 2), [mark(8, 0, 3)]).color, 1);
    assert.equal(board.release(at(20, 0)), false);
    assert.equal(board.release(at(1, 9)), true, '같은 심볼의 다른 사용처 위에서도 풀린다');
    assert.deepEqual(board.all.map(p => p.color), [1]);
    assert.equal(board.pin(at(5, 0), [mark(5, 0, 2)]).color, 0, '풀린 칸을 다시 쓴다');
    assert.equal(board.pin(at(6, 0), [mark(6, 0, 2)]).color, 1, '칸이 차면 가장 오래된 고정(칸 1)을 밀어낸다');
    assert.deepEqual(board.all.map(p => spans(p.marks)[0]), ['5:0-2', '6:0-2']);
    board.clear();
    assert.equal(board.all.length, 0);
});

test('고정한 강조는 편집을 따라 옮기고, 다시 물은 결과가 비면 풀린다', () => {
    const board = new PinBoard(6);
    const pin = board.pin(at(4, 5), [mark(2, 4, 9), mark(4, 4, 9, true), mark(6, 0, 5)]);
    board.shift(change(0, 0, 0, 0, '// 주석\n'));
    assert.deepEqual(spans(pin.marks), ['3:4-9', '5:4-9', '7:0-5']);
    assert.deepEqual(pin.anchor, at(5, 4));
    board.shift(change(5, 0, 5, 0, 'x = '));
    assert.deepEqual(spans(pin.marks), ['3:4-9', '5:8-13', '7:0-5']);
    board.shift(change(7, 0, 7, 5, ''));
    assert.deepEqual(spans(pin.marks), ['3:4-9', '5:8-13'], '통째로 지워진 강조는 뺀다');
    board.shift(change(5, 13, 5, 13, 'Suffix'));
    assert.deepEqual(spans(pin.marks), ['3:4-9', '5:8-13'], '끝에 붙여 쓴 글로 넓어지지 않는다');
    board.refresh(pin, [mark(3, 4, 9)]);
    assert.deepEqual(spans(board.all[0].marks), ['3:4-9']);
    board.refresh(pin, []);
    assert.equal(board.all.length, 0);
});

test('고정한 줄을 지우거나 고쳐도 고정이 다른 심볼로 옮겨 가지 않는다', () => {
    const board = new PinBoard(6);
    const pin = board.pin(at(5, 4), [mark(1, 4, 9), mark(5, 4, 9), mark(8, 0, 5)]);
    board.shift(change(5, 0, 6, 0, ''));
    assert.deepEqual([spans(pin.marks), pin.anchor], [['1:4-9', '7:0-5'], at(1, 4)], '고정한 줄을 지우면 남은 강조로 묻는다');
    // 고정한 자리에 다른 이름을 덮어쓰거나 이어 쓴다
    board.shift(change(1, 4, 1, 9, 'other'));
    assert.deepEqual(pin.anchor, at(7, 0));
    board.shift(change(7, 5, 7, 5, 'X'));
    assert.deepEqual(pin.anchor, at(7, 0), '모두 닿았으면 그대로');
    board.shift(change(0, 0, 9, 0, ''));
    assert.equal(board.all.length, 0, '하나도 남지 않으면 푼다');
    // 다시 묻기 전에 셋 가운데 둘을 덮어쓴다(여러 커서는 뒤에서부터 온다)
    const three = board.pin(at(1, 0), [mark(1, 0, 3), mark(2, 0, 3), mark(3, 0, 3)]);
    board.shift(change(2, 0, 2, 3, 'other'));
    board.shift(change(1, 0, 1, 3, 'other'));
    assert.deepEqual(three.anchor, at(3, 0), '앞서 닿은 강조로 돌아가지 않는다');
    board.refresh(three, [mark(3, 0, 3)]);
    assert.equal(three.marks[0].touched, undefined);
});
