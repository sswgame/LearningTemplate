// 명령이 사용자에게 묻는 창구. VS Code 를 모르게 두어 묻는 흐름을 Node 에서 테스트한다(구현은 extension.ts).
import type { PinBoard } from './core/pins';
import type { NewSignature } from './core/signature';

export interface PickItem { label: string; description?: string }

export interface Ui {
    /** 한 줄 입력. 닫으면 undefined */
    input(title: string, value: string): Promise<string | undefined>;
    pick<T extends PickItem>(title: string, items: T[]): Promise<T | undefined>;
    pickMany(title: string, labels: string[]): Promise<string[] | undefined>;
    /** 폴더 고르기. near 는 처음 보여 줄 파일의 URI, 결과는 절대 경로 */
    folder(label: string, near: string): Promise<string | undefined>;
    /** 작업 영역의 C · C++ 파일 URI 전부 */
    sourceFiles(): Promise<string[]>;
    /** 그 문서에 고정한 사용처 강조. 바꾼 뒤 showPins 로 다시 그린다 */
    pins(uri: string): PinBoard;
    showPins(uri: string): void;
}

/** 식별자를 물어 받는다. 비우거나 닫거나 식별자가 아니면 undefined */
export async function askName(ui: Ui, title: string, value: string): Promise<string | undefined> {
    const name = await ui.input(title, value);
    return name && /^[A-Za-z_]\w*$/.test(name) ? name : undefined;
}

/** 인자 목록을 고르고 고치는 창. 옛 인자 번호(from)를 들고 다녀 이름 · 순서를 함께 바꿔도 대응이 분명하다. */
export async function editSignature(ui: Ui, current: NewSignature, isConstructor: boolean): Promise<NewSignature | undefined> {
    const next: NewSignature = { returnType: current.returnType, params: current.params.map(p => ({ ...p })) };
    for (;;) {
        type Item = PickItem & { index?: number; run?: 'return' | 'add' | 'apply' };
        const items: Item[] = [{ label: '$(check) 적용', run: 'apply' }];
        if (!isConstructor) items.push({ label: `반환 형식: ${next.returnType}`, run: 'return' });
        next.params.forEach((p, index) => items.push({ label: `${index + 1}. ${p.type} ${p.name}`, description: p.defaultValue && `= ${p.defaultValue}`, index }));
        items.push({ label: '$(add) 인자 추가', run: 'add' });
        const picked = await ui.pick('함수 시그니처 변경', items);
        if (!picked) return undefined;
        if (picked.run === 'apply') return next;
        if (picked.run === 'return') {
            next.returnType = await ui.input('반환 형식', next.returnType) || next.returnType;
        } else if (picked.run === 'add') {
            const type = await ui.input('새 인자의 형식', '');
            if (!type) continue;
            const name = await ui.input('새 인자의 이름', '') ?? '';
            const defaultValue = await ui.input('선언의 기본값(없으면 비움)', '') || undefined;
            const callValue = await ui.input('기존 호출부에 넣을 값(비우면 기본값에 맡김)', '') || undefined;
            next.params.push({ type, name, defaultValue, callValue });
        } else {
            await editParameter(ui, next, picked.index!);
        }
    }
}

async function editParameter(ui: Ui, signature: NewSignature, index: number): Promise<void> {
    const { params } = signature;
    const param = params[index];
    const choice = (await ui.pick(`${param.type} ${param.name}`, ['형식 바꾸기', '이름 바꾸기', '위로', '아래로', '삭제'].map(label => ({ label }))))?.label;
    if (choice === '형식 바꾸기') param.type = await ui.input('형식', param.type) || param.type;
    else if (choice === '이름 바꾸기') param.name = await ui.input('이름', param.name) || param.name;
    else if (choice === '삭제') params.splice(index, 1);
    else if (choice) {
        const to = index + (choice === '위로' ? -1 : 1);
        if (to >= 0 && to < params.length) [params[index], params[to]] = [params[to], params[index]];
    }
}
