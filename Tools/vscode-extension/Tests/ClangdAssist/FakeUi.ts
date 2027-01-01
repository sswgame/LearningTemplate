// 테스트용 Ui: 물음마다 미리 적어 둔 답을 차례로 준다. 답이 모자라면 던진다(뜻밖의 물음을 놓치지 않게).
import { PinBoard } from '../../Source/ClangdAssist/Pins';
import { PickItem, Ui } from '../../Source/ClangdAssist/Ui';

export type Answer = string | string[] | undefined | ((labels: string[]) => string | string[] | undefined);

export interface FakeUi extends Ui {
    /** 받은 물음의 제목(차례대로) */
    asked: string[];
}

export function fakeUi(answers: Answer[], files: string[] = []): FakeUi {
    const queue = [...answers];
    const asked: string[] = [];
    const boards = new Map<string, PinBoard>();
    const next = (title: string, labels: string[]): string | string[] | undefined => {
        asked.push(title);
        if (queue.length === 0) throw new Error(`답이 없는 물음: ${title} [${labels.join(' | ')}]`);
        const answer = queue.shift();
        return typeof answer === 'function' ? answer(labels) : answer;
    };
    return {
        asked,
        input: async (title, value) => next(title, [value]) as string | undefined,
        pick: async <T extends PickItem>(title: string, items: T[]) => {
            const answer = next(title, items.map(i => i.label));
            if (answer === undefined) return undefined;
            const found = items.find(i => i.label === answer || i.label.includes(answer as string));
            if (!found) throw new Error(`'${answer}' 항목이 없습니다: ${title} [${items.map(i => i.label).join(' | ')}]`);
            return found;
        },
        pickMany: async (title, labels) => next(title, labels) as string[] | undefined,
        folder: async title => next(title, []) as string | undefined,
        sourceFiles: async () => files,
        pins: uri => boards.get(uri) ?? boards.set(uri, new PinBoard(6)).get(uri)!,
        showPins: () => {},
    };
}
