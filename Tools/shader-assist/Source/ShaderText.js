'use strict';

/**
 * @file ShaderText.js
 * @brief HLSL 글 하나에서 `#include` · 매크로 · 함수 선언과 조건에 쓴 이름을 읽습니다. VS Code 를 모르므로 테스트가 그대로 부릅니다.
 * @details 전처리기를 돌리지 않습니다. `#if` 의 모든 갈래를 읽고, 갈래마다 중괄호 깊이를 되돌려 갈래 하나만 연 괄호가 뒤를 어긋나게 하지 않습니다.
 *          매크로가 만드는 이름(`##`)은 글에 없어 찾지 못합니다.
 */

const SymbolType = Object.freeze({ Macro: 'macro', Function: 'function' });

const kIdentifier = '[A-Za-z_]\\w*';

/** @brief 지운 자리의 길이와 줄바꿈을 지켜, 글자 자리가 원문과 같게 합니다. */
function blankInternal(text) {
    return text.replace(/[^\r\n]/g, ' ');
}

/** @brief 주석을 빈칸으로 바꿉니다. 문자열 안의 `//` 는 주석이 아닙니다. */
function maskComments(text) {
    return text.replace(/\/\/[^\r\n]*|\/\*[\s\S]*?(?:\*\/|$)|"(?:[^"\\\r\n]|\\.)*"/g, (match) => (match[0] === '"' ? match : blankInternal(match)));
}

/** @brief 글자 자리 → `{ line, character }`(0 부터)를 푸는 함수를 만듭니다. */
function makePositionFinderInternal(text) {
    const lineStarts = [0];
    for (const match of text.matchAll(/\n/g))
        lineStarts.push(match.index + 1);
    return (offset) => {
        let low = 0;
        let high = lineStarts.length - 1;
        while (low < high) {
            const middle = (low + high + 1) >> 1;
            if (lineStarts[middle] <= offset)
                low = middle;
            else
                high = middle - 1;
        }
        return { line: low, character: offset - lineStarts[low] };
    };
}

/** @brief @p line 바로 위에 붙은 주석의 글입니다(없으면 빈 글). 빈 줄로 떨어진 주석은 이 선언의 것이 아닙니다. */
function readCommentAboveInternal(lineList, line) {
    let begin = line;
    if (begin > 0 && lineList[begin - 1].trimEnd().endsWith('*/')) {
        do
            begin -= 1;
        while (begin > 0 && !lineList[begin].includes('/*'));
        if (!lineList[begin].trimStart().startsWith('/*'))
            return '';   // 앞 선언의 줄 끝 주석이다
    } else {
        while (begin > 0 && lineList[begin - 1].trimStart().startsWith('//'))
            begin -= 1;
    }
    return lineList.slice(begin, line).map((text) => text.trim().replace(/^\/\*+\s?|^\*(?!\/)\s?|^\/\/+[!/]?\s?/, '').replace(/\s*\*+\/$/, '').replace(/^@(?:brief|details)\s+/, '')).join('\n').trim();
}

/**
 * @brief 전처리 줄을 뺀 글(@p code)에서 함수 선언 · 정의를 찾습니다. 최상위와 구조체 안만 봅니다(함수 본문의 호출은 선언이 아니다).
 * @param conditionals `#if` 계열 줄 `[{ keyword, start, end }]` 입니다.
 * @return `[{ name, nameOffset, qualifier, bDefinition, start, end }]`
 */
function scanFunctionsInternal(code, conditionals) {
    const functions = [];
    const branches = [];
    /** @brief 열린 중괄호입니다. 구조체면 이름, 그 밖(함수 본문 · cbuffer · 초기화)이면 null 입니다. */
    let scopes = [];
    let parenthesisDepth = 0;
    let statementStart = 0;
    let candidate = null;

    const finishStatement = (end, next, bDefinition) => {
        if (candidate !== null)
            functions.push({ ...candidate, bDefinition, end });
        candidate = null;
        parenthesisDepth = 0;
        statementStart = next;
    };
    const handleConditional = ({ keyword, start, end }) => {
        if (keyword.startsWith('if'))
            branches.push([...scopes]);
        else if (keyword === 'endif')
            branches.pop();
        else if (branches.length > 0) {   // else · elif — 앞 갈래가 열고 닫은 괄호를 없던 일로 한다
            finishStatement(start, end, false);
            scopes = [...branches[branches.length - 1]];
        }
    };
    const findCandidate = (offset) => {
        const head = code.slice(statementStart, offset);
        const nameMatch = new RegExp(`(?:(${kIdentifier}(?:::${kIdentifier})*)::)?(${kIdentifier})\\s*$`).exec(head);
        if (nameMatch === null)
            return null;
        const typeMatch = /(?:[\w<>,]+\s+)+$/.exec(head.slice(0, nameMatch.index));   // 반환 형식이 앞에 없으면 매크로 부르기다
        if (typeMatch === null || head.slice(0, nameMatch.index).includes('=') || /^[A-Z][A-Z0-9_]*$/.test(nameMatch[2]))
            return null;   // 함수 이름은 camelCase 라 모두 대문자면 매크로다
        const nameOffset = statementStart + nameMatch.index + nameMatch[0].trimEnd().length - nameMatch[2].length;
        return { name: nameMatch[2], nameOffset, qualifier: nameMatch[1] || scopes[scopes.length - 1] || '', start: statementStart + typeMatch.index };
    };

    let conditionalIndex = 0;
    for (const { 0: mark, index } of code.matchAll(/[{}();]/g)) {
        for (; conditionalIndex < conditionals.length && conditionals[conditionalIndex].start < index; ++conditionalIndex)
            handleConditional(conditionals[conditionalIndex]);
        if (mark === '(') {
            if (parenthesisDepth === 0 && candidate === null && !scopes.includes(null))
                candidate = findCandidate(index);
            parenthesisDepth += 1;
        } else if (mark === ')') {
            parenthesisDepth = Math.max(0, parenthesisDepth - 1);
            if (parenthesisDepth === 0 && candidate === null)
                statementStart = index + 1;   // 세미콜론 없는 매크로 부르기다. 다음 글부터 새 선언으로 본다
        } else if (mark === '}') {
            scopes.pop();
            finishStatement(index, index + 1, false);
        } else if (mark === '{') {
            const structMatch = new RegExp(`\\b(?:struct|class|interface)\\s+(${kIdentifier})\\s*(?::[^;{}]*)?$`).exec(code.slice(statementStart, index));
            const bFunction = candidate !== null;
            finishStatement(index, index + 1, true);
            scopes.push(structMatch !== null && !bFunction ? structMatch[1] : null);
        } else if (parenthesisDepth === 0) {
            finishStatement(index, index + 1, false);
        }
    }
    return functions;
}

/**
 * @brief HLSL 글 하나를 읽습니다.
 * @return `{ includeList: [{ spec, line, start, end }], conditionNames: [이름], symbols: [{ type, name, qualifier, bDefinition, line, character, parameterList, source, comment }] }`.
 *         `start` · `end` 는 따옴표를 뺀 경로의 글자 자리, `qualifier` 는 멤버 함수의 구조체 이름(없으면 빈 글), `source` 는 선언의 원문, `parameterList` 는 인자 있는 매크로의 인자 이름(그 밖은 null)입니다.
 *         `conditionNames` 은 `#if` · `#ifdef` · `#ifndef` · `#elif` 가 묻는 이름입니다(파일 머리의 include 가드는 뺀다).
 */
function parseShader(text) {
    const lineList = text.split(/\r?\n/);
    const findPosition = makePositionFinderInternal(text);
    const includeList = [];
    const symbols = [];
    const conditionals = [];
    const conditionNameSet = new Set();
    const addSymbol = (type, name, qualifier, bDefinition, nameOffset, start, end, parameterList) => {
        symbols.push({
            type, name, qualifier, bDefinition, parameterList, ...findPosition(nameOffset), source: text.slice(start, end).trim(), comment: readCommentAboveInternal(lineList, findPosition(start).line),
        });
    };

    const maskedText = maskComments(text);
    const code = maskedText.replace(/^[ \t]*#[ \t]*(\w+)(?:\\\r?\n|[^\r\n])*/gm, (directive, keyword, offset) => {
        const end = offset + directive.length;
        if (keyword === 'include') {
            const match = /"([^"]*)"|<([^>]*)>/.exec(directive);
            if (match !== null) {
                const { line, character } = findPosition(offset + match.index + 1);
                includeList.push({ spec: match[1] || match[2] || '', line, start: character, end: character + match[0].length - 2 });
            }
        } else if (keyword === 'define') {
            const match = new RegExp(`^([ \\t]*#[ \\t]*define[ \\t]+)(${kIdentifier})(?:\\(([^)]*)\\))?`).exec(directive);
            if (match !== null) {
                const parameterList = match[3] === undefined ? null : match[3].split(',').map((parameter) => parameter.trim()).filter((parameter) => parameter !== '');
                addSymbol(SymbolType.Macro, match[2], '', true, offset + match[1].length, offset, end, parameterList);
            }
        } else if (/^(?:if|ifdef|ifndef|elif|else|endif)$/.test(keyword)) {
            const bGuard = keyword === 'ifndef' && conditionals.length === 0 && new RegExp(`^\\s*#\\s*ifndef\\s+(${kIdentifier})\\s*#\\s*define\\s+\\1\\b`).test(maskedText.slice(offset));
            const nameList = bGuard || /^(?:else|endif)$/.test(keyword) ? [] : directive.slice(directive.indexOf(keyword) + keyword.length).match(/(?<!\w)[A-Za-z_]\w*/g) || [];
            nameList.filter((name) => name !== 'defined').forEach((name) => conditionNameSet.add(name));
            conditionals.push({ keyword, start: offset, end });
        }
        return blankInternal(directive);
    }).replace(/"(?:[^"\\\r\n]|\\.)*"/g, blankInternal);

    for (const { name, nameOffset, qualifier, bDefinition, start, end } of scanFunctionsInternal(code, conditionals))
        addSymbol(SymbolType.Function, name, qualifier, bDefinition, nameOffset, start, end, null);
    return { includeList, conditionNames: Array.from(conditionNameSet), symbols };
}

/**
 * @brief 글 한 줄의 @p character 자리에 있는 이름입니다. 이름이 아니면 null 입니다.
 * @return `{ name, qualifier, bMember, start, end }` — `Bloom::apply` 의 `apply` 면 `qualifier` 가 `Bloom`, `a.load` 의 `load` 면 `bMember` 가 참입니다.
 */
function findNameAt(lineText, character) {
    const match = Array.from(lineText.matchAll(/[A-Za-z_]\w*/g)).find(({ 0: name, index }) => index <= character && character <= index + name.length);
    if (match === undefined)
        return null;
    const before = lineText.slice(0, match.index);
    const qualifierMatch = /([A-Za-z_]\w*)\s*::\s*$/.exec(before);
    return { name: match[0], qualifier: qualifierMatch === null ? '' : qualifierMatch[1], bMember: /[\w)\]]\s*\.\s*$/.test(before), start: match.index, end: match.index + match[0].length };
}

module.exports = {
    SymbolType,
    maskComments,
    parseShader,
    findNameAt,
};
