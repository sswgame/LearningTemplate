/** [start, end) 를 build 결과로 바꾼다. build 는 안쪽 편집이 적용된 원문 조각을 slice 로 받는다(중첩 호출 `f(f(1), 2)`). */
export interface NestedEdit {
    start: number;
    end: number;
    build: (slice: (start: number, end: number) => string) => string;
}

export interface OffsetEdit { start: number; end: number; newText: string }

/** 겹치는 편집을 바깥 것 하나로 합친다. 결과는 서로 겹치지 않는다. */
export function composeEdits(text: string, edits: NestedEdit[]): OffsetEdit[] {
    // 같은 자리의 삽입(길이 0)은 그 자리에서 시작하는 교체보다 앞이다
    const sorted = [...edits].sort((a, b) => a.start - b.start || Number(b.start === b.end) - Number(a.start === a.end) || b.end - a.end);
    const render = (from: number, to: number, inside: NestedEdit[]): string => {
        let out = '';
        let at = from;
        for (let i = 0; i < inside.length; i++) {
            const edit = inside[i];
            if (edit.start < at || edit.end > to) continue;
            const nested = inside.slice(i + 1).filter(e => e.start >= edit.start && e.end <= edit.end);
            out += text.slice(at, edit.start) + edit.build((s, e) => render(s, e, nested));
            at = edit.end;
        }
        return out + text.slice(at, to);
    };
    const result: OffsetEdit[] = [];
    for (let i = 0; i < sorted.length; i++) {
        const edit = sorted[i];
        const previous = result[result.length - 1];
        if (previous && edit.start < previous.end) {
            if (edit.end > previous.end) throw new Error('편집 범위가 서로 걸칩니다. 아무것도 바꾸지 않았습니다.');
            continue;
        }
        if (edit.start === edit.end) {
            const newText = edit.build(() => '');
            // 같은 자리의 삽입 둘은 적은 순서대로 잇는다(따로 두면 적용 순서가 뒤집힌다)
            if (previous && previous.start === edit.start && previous.end === edit.end) previous.newText += newText;
            else result.push({ start: edit.start, end: edit.end, newText });
            continue;
        }
        const newText = render(edit.start, edit.end, sorted.slice(i));
        result.push({ start: edit.start, end: edit.end, newText });
    }
    return result;
}

export function applyEdits(text: string, edits: OffsetEdit[]): string {
    let out = text;
    for (const edit of [...edits].sort((a, b) => b.start - a.start || b.end - a.end)) {
        out = out.slice(0, edit.start) + edit.newText + out.slice(edit.end);
    }
    return out;
}
