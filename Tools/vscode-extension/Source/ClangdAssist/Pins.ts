// 고정한 사용처 강조의 상태(문서 하나). 그리기와 이벤트는 VS Code 배선(Highlights.ts)이 한다.
import type { Position, Range } from '../Common/CppText';

/** 강조 한 곳. write 는 값을 쓰는 곳(대입 · 증감) */
export interface Mark {
    range: Range;
    write: boolean;
    /** 다시 묻기 전에 편집이 닿았다. 이제 다른 이름일 수 있다 */
    touched?: boolean;
}

export interface Pin {
    /** 색 칸 번호 */
    color: number;
    /** 다시 물을 때 쓰는 자리(강조 한 곳의 시작) */
    anchor: Position;
    marks: Mark[];
}

/** 문서 편집 하나: range 를 text 로 바꿨다 */
export interface TextChange { range: Range; text: string }

const compare = (a: Position, b: Position): number => a.line - b.line || a.character - b.character;
const containsPosition = (range: Range, p: Position): boolean => compare(range.start, p) <= 0 && compare(p, range.end) <= 0;

/**
 * 편집을 지난 뒤의 위치. 지워진 구간 안은 구간 시작으로 모인다.
 * 넣은 자리와 꼭 같은 위치는 stick 이 'right' 면 넣은 글 뒤로 밀리고(이름 앞에 글을 넣으면 이름이 밀린다) 'left' 면 그대로다.
 */
export function shiftPosition(p: Position, change: TextChange, stick: 'left' | 'right'): Position {
    const { start, end } = change.range;
    const toStart = compare(p, start);
    if (toStart < 0 || toStart === 0 && stick === 'left') return p;
    if (compare(p, end) < 0) return start;
    const lines = change.text.split('\n');
    const added = lines.length - 1;
    const last = lines[added].length;
    return {
        line: p.line - (end.line - start.line) + added,
        character: p.line === end.line ? p.character - end.character + (added ? last : start.character + last) : p.character,
    };
}

/** 색 칸 수만큼 심볼을 함께 고정한다. 칸이 다 차면 가장 오래된 고정을 푼다. */
export class PinBoard {
    private pins: Pin[] = [];

    constructor(private readonly colorCount: number) {}

    get all(): readonly Pin[] {
        return this.pins;
    }

    /** position 이 고정한 강조 위면 그 고정을 푼다 */
    release(position: Position): boolean {
        const at = this.pins.findIndex(pin => pin.marks.some(mark => containsPosition(mark.range, position)));
        if (at < 0) return false;
        this.pins.splice(at, 1);
        return true;
    }

    pin(position: Position, marks: Mark[]): Pin {
        if (this.pins.length >= this.colorCount) this.pins.shift();
        const used = new Set(this.pins.map(pin => pin.color));
        let color = 0;
        while (used.has(color)) color++;
        const anchor = marks.find(mark => containsPosition(mark.range, position))?.range.start ?? position;
        const pin: Pin = { color, anchor, marks };
        this.pins.push(pin);
        return pin;
    }

    clear(): void {
        this.pins = [];
    }

    /**
     * 편집을 지나 자리를 옮긴다. 통째로 지워진 강조는 빼고, 하나도 남지 않으면 고정을 푼다.
     * 다시 물을 자리는 편집이 닿지 않은 강조로 옮긴다: 닿은 자리는 이제 다른 이름일 수 있어 고정이 그 심볼로 옮겨 간다.
     */
    shift(change: TextChange): void {
        const isTouched = ({ range }: Mark): boolean => compare(change.range.start, range.end) <= 0 && compare(range.start, change.range.end) <= 0;
        this.pins = this.pins.filter(pin => {
            const moved = pin.marks
                .map(mark => ({
                    isAnchor: compare(mark.range.start, pin.anchor) === 0,
                    mark: { ...mark, touched: mark.touched || isTouched(mark), range: { start: shiftPosition(mark.range.start, change, 'right'), end: shiftPosition(mark.range.end, change, 'left') } },
                }))
                .filter(({ mark }) => compare(mark.range.start, mark.range.end) < 0);
            pin.marks = moved.map(m => m.mark);
            const anchor = moved.find(m => m.isAnchor && !m.mark.touched) ?? moved.find(m => !m.mark.touched) ?? moved.find(m => m.isAnchor) ?? moved[0];
            if (anchor) pin.anchor = anchor.mark.range.start;
            return anchor !== undefined;
        });
    }

    /** clangd 에 다시 물은 결과로 바꾼다. 심볼이 없어졌으면(빈 결과) 고정을 푼다 */
    refresh(pin: Pin, marks: Mark[]): void {
        if (marks.length > 0) pin.marks = marks;
        else this.pins = this.pins.filter(p => p !== pin);
    }
}
