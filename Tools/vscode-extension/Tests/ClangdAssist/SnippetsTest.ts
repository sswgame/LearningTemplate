// 스니펫이 이 저장소 서식(.clang-format: Allman · 괄호 안 공백 · 제어문 뒤 공백)을 따르는지 본다.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { kExtensionRoot } from '../../Source/Common/ExtensionRoot';
import { renderSnippetTable, Snippet } from '../../Source/Manifest';

const SNIPPETS = JSON.parse(readFileSync(join(kExtensionRoot, 'Snippets', 'Cpp.json'), 'utf8')) as Record<string, Snippet>;

/** 탭 정지 · 자리 표시자를 낱말로 바꾼 줄(괄호 · 중괄호를 세려고) */
const plain = (line: string): string => line.replace(/\$\{[^{}]*\}/g, 'x').replace(/\$\d+/g, '');

test('스니펫: 앞말이 겹치지 않고 설명 · 몸통이 있다', () => {
    const prefixes = Object.values(SNIPPETS).map(s => s.prefix);
    assert.equal(new Set(prefixes).size, prefixes.length);
    for (const [name, snippet] of Object.entries(SNIPPETS)) {
        assert.ok(snippet.prefix && snippet.description && Array.isArray(snippet.body) && snippet.body.length > 0, name);
    }
    const table = renderSnippetTable(SNIPPETS);
    for (const snippet of Object.values(SNIPPETS)) assert.ok(table.includes(`\`${snippet.prefix}\``), snippet.prefix);
});

test('스니펫: 서식 규칙을 따른다', () => {
    for (const [name, snippet] of Object.entries(SNIPPETS)) {
        const lines = snippet.body.map(plain);
        const text = lines.join('\n');
        assert.equal(text.split('{').length, text.split('}').length, `${name}: 중괄호 짝`);
        for (const [at, line] of lines.entries()) {
            assert.doesNotMatch(snippet.body[at], /^ /, `${name}: 들여쓰기는 탭(편집기 설정으로 바뀐다)`);
            assert.doesNotMatch(snippet.body[at], /\s$/, `${name}: 줄 끝 공백`);
            assert.doesNotMatch(line, /\b(if|for|while|switch)\(/, `${name}: 제어문 뒤 공백`);
            assert.doesNotMatch(line, /\((?=[^\s)])|(?<=[^\s(])\)/, `${name}: 괄호 안 공백`);
            // Allman: 여는 중괄호는 제 줄에
            if (line.includes('{')) assert.match(line, /^\t*\{$/, `${name}: 여는 중괄호`);
        }
        if (snippet.description.includes('감싼다')) assert.ok(snippet.body.join('\n').includes('${TM_SELECTED_TEXT}'), `${name}: 선택한 글`);
    }
});
