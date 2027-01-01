/**
 * @file CommentScanner.ts
 * @brief C · C++ · HLSL 글의 주석을 접을 범위(줄 번호)로 고릅니다. 글 가르기는 `CppText.ts` 의 `scanSpans` 가 합니다. VS Code 에 기대지 않아 단위 테스트가 그대로 부릅니다.
 * @details 줄 번호는 0 부터(VS Code `FoldingRange` 와 같은)입니다.
 */

import { Lines, scanSpans } from '../Common/CppText';

/** @brief 파일 머리로 보는 Doxygen 태그입니다. */
const kFileTagPattern = /[@\\]file\b/;
/** @brief 파일 머리를 끝내지 않는 지시문입니다(`#pragma once` 뒤에 `@file` 블록이 오는 흔한 모양). */
const kPragmaOncePattern = /^\s*#[ \t]*pragma[ \t]+once\b/;

export interface Comment {
    startLine: number;
    endLine: number;
    /** @brief `//` 주석이면 참, 블록 주석이면 거짓입니다. */
    bLine: boolean;
    /** @brief `///` · `//!` · `/**` · `/*!` 문서 주석이면 참입니다(`////` · 빈 블록은 아님 — Doxygen 규칙). */
    bDoc: boolean;
    /** @brief 시작 줄에서 주석 앞에 코드가 없으면 참입니다(줄 끝 주석이 아님). */
    bOwnLine: boolean;
    /** @brief 끝 줄에서 주석 뒤에 코드가 있으면 참입니다. */
    bCodeAfter: boolean;
    text: string;
}

/** @brief `firstCodeLine` 은 주석 · `#pragma once` 가 아닌 첫 글자의 줄이고, 없으면 -1 입니다. */
export interface CommentScan { listComment: Comment[]; firstCodeLine: number }

/** @brief 글의 주석을 모두 찾습니다. */
export function scanComments(text: string): CommentScan {
    const lines = new Lines(text);
    const findLine = (offset: number): number => lines.positionAt(offset).line;
    const listComment: Comment[] = [];
    let lastCodeLine = -1;
    let firstCodeLine = -1;

    /** @brief 두 주석 사이(또는 글의 끝)에 낀 코드의 줄을 적습니다. */
    const readGap = (start: number, end: number): void => {
        const gap = text.slice(start, end);
        const trimmed = gap.trimStart();
        if (trimmed === '')
            return;
        const codeStart = end - trimmed.length;
        const codeStartLine = findLine(codeStart);
        for (let index = listComment.length - 1; index >= 0 && listComment[index].endLine === codeStartLine; --index)
            listComment[index].bCodeAfter = true;
        lastCodeLine = findLine(start + gap.trimEnd().length - 1);
        if (firstCodeLine >= 0)
            return;
        const afterPragma = trimmed.replace(kPragmaOncePattern, '').trimStart();
        if (afterPragma !== '')
            firstCodeLine = findLine(end - afterPragma.length);
    };

    let gapStart = 0;
    for (const { type, start, end } of scanSpans(text)) {
        if (type === 'literal')
            continue;
        readGap(gapStart, start);
        gapStart = end;
        const commentText = text.slice(start, end);
        const startLine = findLine(start);
        listComment.push({
            startLine, endLine: findLine(end - 1), bLine: type === 'lineComment', bOwnLine: lastCodeLine !== startLine, bCodeAfter: false, text: commentText,
            bDoc: type === 'lineComment' ? /^\/\/(?:\/(?!\/)|!)/.test(commentText) : /^\/\*(?:\*(?!\/)|!)/.test(commentText),
        });
    }
    readGap(gapStart, text.length);
    return { listComment, firstCodeLine };
}

/** @brief 접는 범위의 종류입니다 — 무엇을 접을지 고르는 단위입니다(설정 `commentFold.types`, 종류별 명령). */
export enum FoldType {
    /** @brief 파일 머리: 첫 코드 줄 앞의 주석(`#pragma once` 는 코드로 치지 않는다)과 `@file` · `\file` 태그가 든 주석. */
    Header = 'header',
    /** @brief 문서 주석: `///` · `//!` 줄 묶음과 `/** *\/` · `/*! *\/` 블록. */
    Doc = 'doc',
    /** @brief 그 밖의 주석: `//` 줄 묶음과 `/* *\/` 블록. */
    Plain = 'plain',
}

/** @brief 줄 범위입니다(0 부터, 양 끝 포함). */
export interface LineRange { start: number; end: number }
/** @brief 접으면 start 줄만 보이고 start+1 … end 줄이 숨습니다. */
export interface FoldRange extends LineRange { type: FoldType }

/**
 * @brief 주석 목록에서 접을 범위를 고르고 종류를 붙입니다(start 순).
 * @param minimumLineCount 이 줄 수 이상인 주석만 접습니다(2 보다 작으면 2 — 한 줄은 접을 것이 없다).
 * @details 접는 단위:
 *          - 블록 주석(`/* *\/` · `/** *\/`) 하나.
 *          - 이어진 `//` 줄 묶음. 빈 줄 · 코드 · 블록 주석 · 문서 여부(`///` · `//!` ↔ `//`)가 바뀌는 곳에서 끊긴다.
 *          - 줄 끝 주석(앞에 코드가 있는 주석)은 접지 않는다 — 그 줄에서 시작하는 코드 블록 대신 주석을 고를 수 없다.
 *          - 끝 줄에 코드가 이어지면(`*\/ int x;`) 그 줄은 숨기지 않는다.
 *          파일 머리인 범위는 문서 주석이어도 종류가 `Header` 입니다.
 */
export function collectFoldRanges({ listComment, firstCodeLine }: CommentScan, minimumLineCount: number): FoldRange[] {
    if (!Number.isInteger(minimumLineCount))
        throw new Error('collectFoldRanges: minimumLineCount 는 정수여야 합니다');
    const listRange: FoldRange[] = [];
    const isHeader = (comment: Comment): boolean => firstCodeLine < 0 || comment.endLine < firstCodeLine || kFileTagPattern.test(comment.text);

    for (let index = 0; index < listComment.length; ++index) {
        const comment = listComment[index];
        if (!comment.bOwnLine)
            continue;
        const listMember = [comment];
        let last = comment;
        for (let next = listComment[index + 1]; comment.bLine && next !== undefined; next = listComment[index + 1]) {
            if (!next.bLine || !next.bOwnLine || next.bDoc !== comment.bDoc || next.startLine !== last.endLine + 1)
                break;
            listMember.push(next);
            last = next;
            ++index;
        }
        const end = last.bCodeAfter ? last.endLine - 1 : last.endLine;
        if (end - comment.startLine + 1 < Math.max(2, minimumLineCount))
            continue;
        const plainType = comment.bDoc ? FoldType.Doc : FoldType.Plain;
        listRange.push({ start: comment.startLine, end, type: listMember.some(isHeader) ? FoldType.Header : plainType });
    }
    return listRange;
}
