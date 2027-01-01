/**
 * @file ShaderText.ts
 * @brief HLSL 글 하나에서 `#include` · 매크로 · 함수 선언과 조건에 쓴 이름을 읽습니다. VS Code 를 모르므로 테스트가 그대로 부릅니다.
 * @details 전처리기를 돌리지 않습니다. `#if` 의 모든 갈래를 읽고, 갈래마다 중괄호 깊이를 되돌려 갈래 하나만 연 괄호가 뒤를 어긋나게 하지 않습니다.
 *          매크로가 만드는 이름(`##`)은 글에 없어 찾지 못합니다.
 */

import { blankComments, blankText, Lines, maskCode, wordStart } from '../Common/CppText';

export enum SymbolType { Macro = 'macro', Function = 'function' }

/** @brief `#include` 줄입니다. `start` · `end` 는 따옴표를 뺀 경로의 글자 자리입니다. */
export interface ShaderInclude { spec: string; line: number; start: number; end: number }
/** @brief 선언 하나입니다. */
export interface ShaderSymbol {
    type: SymbolType;
    name: string;
    /** @brief 멤버 함수의 구조체 이름입니다(없으면 빈 글). */
    qualifier: string;
    bDefinition: boolean;
    line: number;
    character: number;
    /** @brief 인자 있는 매크로의 인자 이름입니다(그 밖은 null). */
    listParameter: string[] | null;
    /** @brief 선언의 원문입니다. */
    source: string;
    comment: string;
}
export interface ShaderFile {
    listInclude: ShaderInclude[];
    /** @brief `#if` · `#ifdef` · `#ifndef` · `#elif` 가 묻는 이름입니다(파일 머리의 include 가드는 뺀다). */
    listConditionName: string[];
    listSymbol: ShaderSymbol[];
}
/** @brief 글에 쓰인 이름입니다. `Bloom::apply` 의 `apply` 면 `qualifier` 가 `Bloom`, `a.load` 의 `load` 면 `bMember` 가 참입니다. */
export interface NameUse { name: string; qualifier: string; bMember: boolean; start: number; end: number }
/** @brief `#if` 계열 줄입니다. */
interface Conditional { keyword: string; start: number; end: number }
interface FunctionCandidate { name: string; nameOffset: number; qualifier: string; start: number }
interface FunctionSpan extends FunctionCandidate { bDefinition: boolean; end: number }

const kIdentifier = '[A-Za-z_]\\w*';

/** @brief @p line 바로 위에 붙은 주석의 글입니다(없으면 빈 글). 빈 줄로 떨어진 주석은 이 선언의 것이 아닙니다. */
function readCommentAbove(listLine: readonly string[], line: number): string {
    let begin = line;
    if (begin > 0 && listLine[begin - 1].trimEnd().endsWith('*/')) {
        do
            begin -= 1;
        while (begin > 0 && !listLine[begin].includes('/*'));
        if (!listLine[begin].trimStart().startsWith('/*'))
            return '';   // 앞 선언의 줄 끝 주석이다
    } else {
        while (begin > 0 && listLine[begin - 1].trimStart().startsWith('//'))
            begin -= 1;
    }
    return listLine.slice(begin, line).map((text) => text.trim().replace(/^\/\*+\s?|^\*(?!\/)\s?|^\/\/+[!/]?\s?/, '').replace(/\s*\*+\/$/, '').replace(/^@(?:brief|details)\s+/, '')).join('\n').trim();
}

/** @brief 전처리 줄을 뺀 글(@p code)에서 함수 선언 · 정의를 찾습니다. 최상위와 구조체 안만 봅니다(함수 본문의 호출은 선언이 아니다). */
function scanFunctions(code: string, listConditional: readonly Conditional[]): FunctionSpan[] {
    const listFunction: FunctionSpan[] = [];
    const listBranch: (string | null)[][] = [];
    /** @brief 열린 중괄호입니다. 구조체면 이름, 그 밖(함수 본문 · cbuffer · 초기화)이면 null 입니다. */
    let listScope: (string | null)[] = [];
    let parenthesisDepth = 0;
    let statementStart = 0;
    let candidate: FunctionCandidate | null = null;

    const finishStatement = (end: number, next: number, bDefinition: boolean): void => {
        if (candidate !== null)
            listFunction.push({ ...candidate, bDefinition, end });
        candidate = null;
        parenthesisDepth = 0;
        statementStart = next;
    };
    const handleConditional = ({ keyword, start, end }: Conditional): void => {
        if (keyword.startsWith('if'))
            listBranch.push([...listScope]);
        else if (keyword === 'endif')
            listBranch.pop();
        else if (listBranch.length > 0) {   // else · elif — 앞 갈래가 열고 닫은 괄호를 없던 일로 한다
            finishStatement(start, end, false);
            listScope = [...listBranch[listBranch.length - 1]];
        }
    };
    const findCandidate = (offset: number): FunctionCandidate | null => {
        const head = code.slice(statementStart, offset);
        const nameMatch = new RegExp(`(?:(${kIdentifier}(?:::${kIdentifier})*)::)?(${kIdentifier})\\s*$`).exec(head);
        if (nameMatch === null)
            return null;
        const typeMatch = /(?:[\w<>,]+\s+)+$/.exec(head.slice(0, nameMatch.index));   // 반환 형식이 앞에 없으면 매크로 부르기다
        if (typeMatch === null || head.slice(0, nameMatch.index).includes('=') || /^[A-Z][A-Z0-9_]*$/.test(nameMatch[2]))
            return null;   // 함수 이름은 camelCase 라 모두 대문자면 매크로다
        const nameOffset = statementStart + nameMatch.index + nameMatch[0].trimEnd().length - nameMatch[2].length;
        return { name: nameMatch[2], nameOffset, qualifier: nameMatch[1] || listScope[listScope.length - 1] || '', start: statementStart + typeMatch.index };
    };

    let conditionalIndex = 0;
    for (const { 0: mark, index } of code.matchAll(/[{}();]/g)) {
        for (; conditionalIndex < listConditional.length && listConditional[conditionalIndex].start < index; ++conditionalIndex)
            handleConditional(listConditional[conditionalIndex]);
        if (mark === '(') {
            if (parenthesisDepth === 0 && candidate === null && !listScope.includes(null))
                candidate = findCandidate(index);
            parenthesisDepth += 1;
        } else if (mark === ')') {
            parenthesisDepth = Math.max(0, parenthesisDepth - 1);
            if (parenthesisDepth === 0 && candidate === null)
                statementStart = index + 1;   // 세미콜론 없는 매크로 부르기다. 다음 글부터 새 선언으로 본다
        } else if (mark === '}') {
            listScope.pop();
            finishStatement(index, index + 1, false);
        } else if (mark === '{') {
            const structMatch = new RegExp(`\\b(?:struct|class|interface)\\s+(${kIdentifier})\\s*(?::[^;{}]*)?$`).exec(code.slice(statementStart, index));
            const bFunction = candidate !== null;
            finishStatement(index, index + 1, true);
            listScope.push(structMatch !== null && !bFunction ? structMatch[1] : null);
        } else if (parenthesisDepth === 0) {
            finishStatement(index, index + 1, false);
        }
    }
    return listFunction;
}

export function parseShader(text: string): ShaderFile {
    const listLine = text.split(/\r?\n/);
    const lines = new Lines(text);
    const listInclude: ShaderInclude[] = [];
    const listSymbol: ShaderSymbol[] = [];
    const listConditional: Conditional[] = [];
    const uniqueConditionName = new Set<string>();
    const addSymbol = (type: SymbolType, name: string, qualifier: string, bDefinition: boolean, nameOffset: number, start: number, end: number, listParameter: string[] | null): void => {
        listSymbol.push({
            type, name, qualifier, bDefinition, listParameter, ...lines.positionAt(nameOffset), source: text.slice(start, end).trim(), comment: readCommentAbove(listLine, lines.positionAt(start).line),
        });
    };

    const maskedText = blankComments(text);
    const code = maskCode(maskedText.replace(/^[ \t]*#[ \t]*(\w+)(?:\\\r?\n|[^\r\n])*/gm, (directive: string, keyword: string, offset: number) => {
        const end = offset + directive.length;
        if (keyword === 'include') {
            const match = /"([^"]*)"|<([^>]*)>/.exec(directive);
            if (match !== null) {
                const { line, character } = lines.positionAt(offset + match.index + 1);
                listInclude.push({ spec: match[1] || match[2] || '', line, start: character, end: character + match[0].length - 2 });
            }
        } else if (keyword === 'define') {
            const match = new RegExp(`^([ \\t]*#[ \\t]*define[ \\t]+)(${kIdentifier})(?:\\(([^)]*)\\))?`).exec(directive);
            if (match !== null) {
                const listParameter = match[3] === undefined ? null : match[3].split(',').map((parameter) => parameter.trim()).filter((parameter) => parameter !== '');
                addSymbol(SymbolType.Macro, match[2], '', true, offset + match[1].length, offset, end, listParameter);
            }
        } else if (/^(?:if|ifdef|ifndef|elif|else|endif)$/.test(keyword)) {
            const bGuard = keyword === 'ifndef' && listConditional.length === 0 && new RegExp(`^\\s*#\\s*ifndef\\s+(${kIdentifier})\\s*#\\s*define\\s+\\1\\b`).test(maskedText.slice(offset));
            const listName = bGuard || /^(?:else|endif)$/.test(keyword) ? [] : directive.slice(directive.indexOf(keyword) + keyword.length).match(/(?<!\w)[A-Za-z_]\w*/g) || [];
            listName.filter((name) => name !== 'defined').forEach((name) => uniqueConditionName.add(name));
            listConditional.push({ keyword, start: offset, end });
        }
        return blankText(directive);
    }));

    for (const { name, nameOffset, qualifier, bDefinition, start, end } of scanFunctions(code, listConditional))
        addSymbol(SymbolType.Function, name, qualifier, bDefinition, nameOffset, start, end, null);
    return { listInclude, listConditionName: Array.from(uniqueConditionName), listSymbol };
}

/** @brief 글 한 줄의 @p character 자리에 있는 이름입니다. 이름이 아니면 null 입니다. */
export function findNameAt(lineText: string, character: number): NameUse | null {
    const start = wordStart(lineText, character);
    const name = /^[A-Za-z_]\w*/.exec(lineText.slice(start))?.[0];
    if (name === undefined)
        return null;
    const before = lineText.slice(0, start);
    const qualifierMatch = /([A-Za-z_]\w*)\s*::\s*$/.exec(before);
    return { name, qualifier: qualifierMatch === null ? '' : qualifierMatch[1], bMember: /[\w)\]]\s*\.\s*$/.test(before), start, end: start + name.length };
}
