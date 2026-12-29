// 명령 표: 명령을 더하고 빼는 한 곳. package.json 의 contributes 와 README 의 명령 표는 여기서 만든다(src/manifest.ts).
// VS Code 를 모른다(묻는 것은 Ui 로) — 표를 Node 에서 읽어 매니페스트를 만들고 단위 테스트한다.
import type { Style } from './core/initializerList';
import type { Position, Range } from './core/text';
import { changeSignature, readSignature } from './features/changeSignature';
import { addMissingInitializers, sortInitializers } from './features/constructors';
import { addForwardDeclaration, addInclude, generateDeclaration } from './features/declare';
import { AccessorStyle, generateAccessors, generateDefinitions } from './features/generate';
import { marksAt } from './features/highlight';
import { contains, DocumentSymbol, emptyResult, FeatureResult, Host, isClassType, isFunctionType, SymbolKind } from './features/host';
import { inlineAt } from './features/inline';
import { introduceField, introduceNamespaceAlias, introduceTypedef } from './features/introduce';
import { moveToFolder } from './features/moveFile';
import { goToCounterpart, goToMember, relatedPlaces } from './features/navigate';
import { generateOperators, OperatorType } from './features/operators';
import { rewrite, Rewrite } from './features/rewrite';
import { safeDelete } from './features/safeDelete';
import { createDerivedClass, generateDocComment, generateFromUsage, generateMock, generateOverrides, overridable } from './features/scaffold';
import { sortDefinitions } from './features/sortDefinitions';
import { addSpecifier, Specifier } from './features/specifiers';
import { syncSignature } from './features/syncSignature';
import { askName, editSignature, Ui } from './ui';

/** 전구를 띄울지 정하는 데 쓰는 커서 자리. 커서가 움직일 때마다 보므로 문서 심볼만으로 정한다. */
export interface Cursor {
    /** 커서를 담는 가장 안쪽 심볼의 LSP SymbolKind */
    symbolType: number | undefined;
    name: string;
    onName: boolean;
    isClass: boolean;
    isFunction: boolean;
    inFunction: boolean;
    line: string;
    selected: boolean;
}

export function cursorAt(symbols: DocumentSymbol[], position: Position, line: string, selected: boolean): Cursor {
    const chain: DocumentSymbol[] = [];
    for (let list = symbols; ;) {
        const found = list.find(s => contains(s.range, position));
        if (!found) break;
        chain.push(found);
        list = found.children ?? [];
    }
    const symbol = chain[chain.length - 1];
    return {
        symbolType: symbol?.kind,
        name: symbol?.name ?? '',
        onName: !!symbol && symbol.selectionRange.start.line === position.line,
        isClass: !!symbol && isClassType(symbol.kind),
        isFunction: !!symbol && isFunctionType(symbol.kind),
        inFunction: chain.some(s => isFunctionType(s.kind)),
        line,
        selected,
    };
}

/** 명령 하나를 돌릴 때 받는 것 */
export interface Invocation {
    host: Host;
    ui: Ui;
    uri: string;
    position: Position;
    selection: Range;
    style: Style & AccessorStyle;
}

/** VS Code 의 CodeActionKind 값. https://code.visualstudio.com/api/references/vscode-api#CodeActionKind */
export type ActionType = 'quickfix' | 'refactor' | 'refactor.rewrite' | 'refactor.inline' | 'refactor.extract';

export const GROUPS = ['이동', '보기', '고치기', '만들기'] as const;

export interface Command {
    /** `clangdAssist.<id>` 가 명령 이름이다 */
    id: string;
    title: string;
    /** README 의 절. place · does 가 같은 이웃 명령은 한 줄로 묶인다 */
    group: typeof GROUPS[number];
    place: string;
    does: string;
    /** 전구에 띄울 때의 종류와 조건. 없으면 명령 팔레트 · 단축키로만 부른다 */
    light?: { actionType: ActionType; when: (cursor: Cursor) => boolean };
    /** 기본 단축키(C · C++ 편집기에서만) */
    key?: string;
    run: (invocation: Invocation) => Promise<FeatureResult | undefined>;
}

export const commandId = (command: Command): string => `clangdAssist.${command.id}`;

const onClassName = (c: Cursor): boolean => c.isClass && c.onName;
const onFunctionName = (c: Cursor): boolean => c.isFunction && c.onName;
const atConstructor = (c: Cursor): boolean => c.symbolType === SymbolKind.Constructor || onClassName(c);

const specifier = (specifierType: Specifier, id: string, title: string): Command => ({
    id, title, group: '고치기', place: '함수 선언 · 정의',
    does: '클래스 밖 정의도 함께 고칩니다. `= delete` 는 쓰는 곳을 알립니다',
    light: { actionType: 'refactor.rewrite', when: onFunctionName },
    run: i => addSpecifier(i.host, i.uri, i.position, specifierType),
});

const operators = (operatorType: OperatorType, id: string, title: string): Command => ({
    id, title, group: '만들기', place: '클래스 이름', does: '클래스 안 `friend` 함수와 필요한 `#include`. C++17',
    light: { actionType: 'refactor.rewrite', when: onClassName },
    run: i => generateOperators(i.host, i.uri, i.position, operatorType, i.style.indentUnit),
});

const rewriting = (rewriteType: Rewrite, title: string, pattern: RegExp): Command => ({
    id: rewriteType, title, group: '고치기', place: '그 문장 · 식',
    does: '뜻이 바뀌는 모양(부동소수 순서 비교, else 가 있는 중첩, 형식이 다른 가지)은 바꾸지 않거나 `!( )` 로 감쌉니다',
    light: { actionType: 'refactor.rewrite', when: c => c.inFunction && pattern.test(c.line) },
    run: i => rewrite(i.host, i.uri, i.position, rewriteType, i.style.indentUnit),
});

const member = (move: 'next' | 'previous', id: string, title: string, key: string): Command => ({
    id, title, group: '이동', place: '어디든', key,
    does: '파일의 다음 · 이전 함수 · 형식 이름으로 갑니다(필드 · 변수는 건너뜁니다). 함수 안에서 이전은 그 함수의 이름입니다',
    run: i => goToMember(i.host, i.uri, i.position, move),
});

export const COMMANDS: Command[] = [
    {
        id: 'goToCounterpart', title: '짝 선언 · 정의로 이동', group: '이동', place: '함수 안 어디든 · 그 밖', key: 'alt+g',
        does: '그 함수의 선언 ↔ 정의로 갑니다(이름 위가 아니어도). 짝이 없거나 함수 밖이면 짝 파일(헤더 ↔ 소스)을 엽니다',
        run: i => goToCounterpart(i.host, i.uri, i.position),
    },
    {
        id: 'goToRelated', title: '관련 위치로 이동…', group: '이동', place: '심볼 · 함수 · 클래스 안', key: 'shift+alt+g',
        does: '선언 · 정의 · 형식 정의 · 기반 함수 · 재정의 · 기반 형식 · 파생 형식 · 짝 파일 · include 한 파일을 한 목록에서 고릅니다',
        run: async i => {
            const places = await relatedPlaces(i.host, i.uri, i.position);
            if (places.length === 0) throw new Error('갈 곳을 찾지 못했습니다');
            const picked = await i.ui.pick('관련 위치', places);
            return picked && { ...emptyResult(), reveal: picked.location };
        },
    },
    member('next', 'nextMember', '다음 함수 · 형식으로 이동', 'ctrl+alt+pagedown'),
    member('previous', 'previousMember', '이전 함수 · 형식으로 이동', 'ctrl+alt+pageup'),
    {
        id: 'goToContaining', title: '감싸는 선언으로 이동', group: '이동', place: '함수 · 클래스 · namespace 안', key: 'ctrl+alt+home',
        does: '커서를 감싸는 가장 안쪽 함수 · 형식 · namespace 의 이름으로 갑니다. 이미 이름 위면 한 겹 바깥으로',
        run: i => goToMember(i.host, i.uri, i.position, 'containing'),
    },
    {
        id: 'pinHighlight', title: '사용처 강조 고정 · 해제', group: '보기', place: '심볼', key: 'ctrl+shift+f7',
        does: '커서의 심볼을 이 파일에서 쓰는 곳을 색으로 고정합니다(값을 쓰는 곳은 테두리). 커서를 옮겨도 남고, 색을 달리해 여섯 개까지 함께 둡니다. '
            + '고정한 심볼 위에서 다시 부르면 풉니다. 글을 고치면 따라 옮기고 다시 맞춥니다',
        run: async i => {
            const board = i.ui.pins(i.uri);
            if (!board.release(i.position)) {
                const marks = await marksAt(i.host, i.uri, i.position);
                if (marks.length === 0) return emptyResult('강조할 심볼이 없습니다');
                board.pin(i.position, marks);
            }
            i.ui.showPins(i.uri);
            return undefined;
        },
    },
    {
        id: 'clearHighlights', title: '고정한 강조 모두 지우기', group: '보기', place: '어디든', does: '이 파일에 고정한 강조를 모두 지웁니다',
        run: async i => {
            i.ui.pins(i.uri).clear();
            i.ui.showPins(i.uri);
            return undefined;
        },
    },
    {
        id: 'addMissingInitializers', title: '빠진 멤버 초기화 추가', group: '고치기', place: '클래스 이름 · 생성자',
        does: '모든 생성자의 초기화 목록에 빠진 멤버를 선언 순서 자리에 넣습니다. 위임 생성자, `= default`, 헤더 기본값이 있는 멤버는 뺍니다. '
            + '이름 · 형식이 같은 생성자 인자가 있으면 그 값을, 복사 · 이동 생성자는 원본의 멤버를 넣습니다',
        light: { actionType: 'quickfix', when: atConstructor },
        run: i => addMissingInitializers(i.host, i.uri, i.position, i.style),
    },
    {
        id: 'sortInitializers', title: '초기화 목록을 선언 순서로 정렬', group: '고치기', place: '클래스 이름 · 생성자',
        does: '기반 클래스, 멤버 선언 순서로 정렬합니다',
        light: { actionType: 'refactor.rewrite', when: atConstructor },
        run: i => sortInitializers(i.host, i.uri, i.position, i.style),
    },
    {
        id: 'changeSignature', title: '함수 시그니처 변경…', group: '고치기', place: '선언 · 정의 · 호출',
        does: '반환 형식, 인자 형식 · 이름, 인자 추가 · 삭제 · 순서를 바꾸고 선언 · 정의 · 오버라이드 · 호출부를 함께 고칩니다',
        light: { actionType: 'refactor', when: onFunctionName },
        run: async i => {
            const found = await readSignature(i.host, i.uri, i.position);
            if (!found) throw new Error('커서 위치에서 함수를 찾지 못했습니다');
            const next = await editSignature(i.ui, found.signature, found.target.isConstructor);
            return next && changeSignature(found.target, next);
        },
    },
    {
        id: 'syncSignature', title: '선언 · 정의를 이 시그니처에 맞추기', group: '고치기', place: '손으로 고친 쪽',
        does: '반대쪽의 반환 형식 · 인자 · cv/ref/noexcept 와 본문의 인자 이름을 맞춥니다. 짝이 끊긴 경우는 같은 이름의 후보가 하나일 때만',
        light: { actionType: 'quickfix', when: onFunctionName },
        run: i => syncSignature(i.host, i.uri, i.position),
    },
    {
        id: 'generateDefinitions', title: '정의 생성', group: '만들기', place: '선언 · 클래스 이름',
        does: '정의가 없는 선언의 몸통을 짝 소스 파일에 만듭니다(없으면 헤더에 `inline`)',
        light: { actionType: 'refactor.rewrite', when: c => (c.isFunction || c.isClass) && c.onName },
        run: i => generateDefinitions(i.host, i.uri, i.position),
    },
    {
        id: 'generateDeclaration', title: '선언 생성', group: '만들기', place: '클래스 밖 정의 · 소스 파일의 함수 정의',
        does: '클래스 밖 멤버 정의는 그 클래스의 public 구역에, 자유 함수는 짝 헤더의 같은 namespace 에 선언을 만듭니다. '
            + '인자의 기본값은 선언으로 옮깁니다. `static` · `virtual` 은 정의에 없어 넣지 않고, 템플릿 함수 · `#if` 가 낀 시그니처 · 소스 파일에만 선언한 형식이면 만들지 않습니다. 짝 헤더가 포함하지 않은 헤더의 형식이면 알립니다',
        light: { actionType: 'quickfix', when: c => onFunctionName(c) && !/;\s*$/.test(c.line) },
        run: i => generateDeclaration(i.host, i.uri, i.position, i.style.indentUnit),
    },
    {
        id: 'addForwardDeclaration', title: '전방 선언 추가', group: '만들기', place: '형식 이름 · 그 형식의 변수',
        does: '`class X;` 를 이 파일에 열린 그 namespace 의 전방 선언 묶음에 이름 순으로(없으면 include 뒤에 namespace 와 함께) 넣고, '
            + '그 헤더를 직접 include 한 줄을 알려 줍니다. 템플릿 · 클래스 안 형식 · 바탕 형식 없는 enum 은 만들지 않습니다',
        // 전방 선언으로 충분한 자리는 함수 밖의 포인터 · 참조 선언이다
        light: { actionType: 'refactor.rewrite', when: c => !c.inFunction && /[*&]/.test(c.line) },
        run: i => addForwardDeclaration(i.host, i.uri, i.position, i.style.indentUnit),
    },
    {
        id: 'addInclude', title: '#include 추가', group: '만들기', place: '선언한 헤더를 직접 포함하지 않은 이름',
        does: '그 이름을 선언한 헤더를 include 합니다. 경로와 넣을 자리는 clangd 가 코드 완성에 붙여 주는 편집을 그대로 씁니다. 후보가 여럿이거나 커서의 심볼과 맞는지 알 수 없으면 고릅니다',
        run: i => addInclude(i.host, i.uri, i.position, async includes => (await i.ui.pick('넣을 include', includes.map(label => ({ label }))))?.label),
    },
    {
        id: 'generateAccessors', title: 'getter · setter 생성', group: '만들기', place: '멤버 · 클래스 이름',
        does: 'public 구역에 만듭니다',
        light: { actionType: 'refactor.rewrite', when: c => onClassName(c) || c.symbolType === SymbolKind.Field },
        run: i => generateAccessors(i.host, i.uri, i.position, i.style),
    },
    {
        id: 'inline', title: '인라인(변수 · 함수 · 형식 별칭)', group: '고치기', place: '변수 · 함수 · 형식 별칭',
        does: '사용처를 값 · 본문 · 형식으로 바꿉니다. 모두 바꾼 때만 선언을 지웁니다',
        light: { actionType: 'refactor.inline', when: c => onFunctionName(c) || c.inFunction || /\b(using|typedef|const|constexpr)\b/.test(c.line) },
        run: i => inlineAt(i.host, i.uri, i.position),
    },
    {
        id: 'introduceField', title: '멤버 만들기…', group: '고치기', place: '멤버 함수 안의 선택한 식 · 지역 변수',
        does: '멤버를 선언하고 대입합니다',
        light: { actionType: 'refactor.extract', when: c => c.inFunction },
        run: async i => {
            const name = await askName(i.ui, '새 멤버 이름', '_');
            return name ? introduceField(i.host, i.uri, i.selection, name, i.style.indentUnit) : undefined;
        },
    },
    {
        id: 'introduceTypedef', title: '형식 별칭 만들기…', group: '고치기', place: '선택한 형식',
        does: '`using` 을 만들고 파일의 같은 형식을 바꿉니다',
        light: { actionType: 'refactor.extract', when: c => c.selected },
        run: async i => {
            const name = await askName(i.ui, '새 별칭 이름', '');
            return name ? introduceTypedef(i.host, i.uri, i.selection, name) : undefined;
        },
    },
    {
        id: 'introduceNamespaceAlias', title: 'namespace 별칭 만들기…', group: '고치기', place: '`a::b::` 한정자',
        does: '`.cpp` 는 파일 범위, 헤더는 함수 안에만 만듭니다',
        light: { actionType: 'refactor.extract', when: c => c.line.includes('::') },
        run: async i => {
            const name = await askName(i.ui, '새 별칭 이름', '');
            return name ? introduceNamespaceAlias(i.host, i.uri, i.position, name) : undefined;
        },
    },
    {
        id: 'safeDelete', title: '안전 삭제', group: '고치기', place: '함수 · 멤버 · 형식 · 전역',
        does: '선언 · 정의 밖에서 쓰거나 재정의하는 곳이 없을 때만 지웁니다',
        light: { actionType: 'refactor', when: c => c.onName },
        run: i => safeDelete(i.host, i.uri, i.position),
    },
    {
        id: 'sortDefinitions', title: '정의를 선언 순서로 정렬', group: '고치기', place: '클래스 · `.cpp`',
        does: '정의를 주석과 함께 옮깁니다. 사이에 도우미 · 매크로 · `#if` 가 있으면 그 앞뒤를 따로 정렬하고 알립니다',
        light: { actionType: 'refactor.rewrite', when: c => onClassName(c) || c.name.includes('::') && c.onName },
        run: i => sortDefinitions(i.host, i.uri, i.position),
    },
    specifier('default', 'makeDefault', '= default 로 바꾸기'),
    specifier('delete', 'makeDelete', '= delete 로 바꾸기'),
    specifier('pure', 'makePure', '순수 가상(= 0)으로 바꾸기'),
    operators('equality', 'generateEquality', '== · != 생성'),
    operators('relational', 'generateRelational', '< · > · <= · >= 생성'),
    operators('stream', 'generateStream', '스트림 출력 << 생성'),
    operators('hash', 'generateHash', 'std::hash 생성'),
    operators('swap', 'generateSwap', 'swap 생성'),
    {
        id: 'generateOverrides', title: '가상 함수 재정의…', group: '만들기', place: '클래스 이름',
        does: '아직 재정의하지 않은 가상 함수(순수 포함)를 골라 선언합니다',
        light: { actionType: 'refactor.rewrite', when: onClassName },
        run: async i => {
            const choices = await overridable(i.host, i.uri, i.position);
            if (choices.length === 0) throw new Error('재정의할 가상 함수가 없습니다');
            const chosen = await i.ui.pickMany('재정의할 함수', choices);
            return chosen && generateOverrides(i.host, i.uri, i.position, chosen, i.style.indentUnit);
        },
    },
    {
        id: 'createDerivedClass', title: '파생 클래스 만들기…', group: '만들기', place: '클래스 이름',
        does: '생성자를 상속하는 뼈대. 순수 가상은 clangd 의 Override pure virtual methods 로 채웁니다',
        light: { actionType: 'refactor', when: onClassName },
        run: async i => {
            const name = await askName(i.ui, '파생 클래스 이름', '');
            return name ? createDerivedClass(i.host, i.uri, i.position, name, i.style.indentUnit) : undefined;
        },
    },
    {
        id: 'generateMock', title: 'Google Mock 클래스 생성', group: '만들기', place: '클래스 이름',
        does: '이 클래스가 선언한 가상 함수의 `MOCK_METHOD`',
        light: { actionType: 'refactor.rewrite', when: onClassName },
        run: i => generateMock(i.host, i.uri, i.position, i.style.indentUnit),
    },
    {
        id: 'generateDocComment', title: '문서 주석 생성', group: '만들기', place: '함수',
        does: '블록 문서 주석 뼈대(`@brief` · `@param` · `@return`). 인자 · 반환이 없으면 한 줄',
        light: { actionType: 'refactor.rewrite', when: onFunctionName },
        run: i => generateDocComment(i.host, i.uri, i.position),
    },
    {
        id: 'generateFromUsage', title: '사용에서 선언 생성', group: '만들기', place: '선언 없는 호출 · 멤버',
        does: '자유 함수 선언, 객체의 클래스에 멤버 함수 · 멤버 변수 선언',
        light: { actionType: 'quickfix', when: c => c.inFunction && /[\w\]]\s*\(|\.|->/.test(c.line) },
        run: i => generateFromUsage(i.host, i.uri, i.position, i.style.indentUnit),
    },
    rewriting('toIf', '?: 를 if 로', /\?/),
    rewriting('toConditional', 'if 를 ?: 로', /\bif\b/),
    rewriting('mergeIf', '중첩 if 합치기', /\bif\b/),
    rewriting('invertIf', '조건을 부정하고 가지 바꾸기', /\bif\b/),
    rewriting('deMorgan', 'De Morgan 적용', /&&|\|\|/),
    rewriting('splitDeclaration', '선언과 대입 나누기', /[^=!<>]=[^=]/),
    rewriting('joinDeclaration', '선언과 대입 합치기', /^\s*[\w:<>*& ]+\s+\w+;/),
    {
        id: 'moveToFolder', title: '파일을 다른 폴더로 옮기기(#include 갱신)…', group: '고치기', place: '`#include` · `#pragma once` 줄',
        does: '파일을 옮기고 그 파일을 가리키는 include 와 그 파일의 상대 include 를 고칩니다',
        light: { actionType: 'refactor', when: c => /^\s*#\s*(include|pragma once)/.test(c.line) },
        run: async i => {
            const folder = await i.ui.folder('여기로 옮기기', i.uri);
            return folder ? moveToFolder(i.host, i.uri, folder, await i.ui.sourceFiles()) : undefined;
        },
    },
];
