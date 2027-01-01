// 실제 clangd 시나리오의 공용 도구: 임시 프로젝트 → 기능 → 디스크에 적용 → 새 clangd 의 진단 0 오류.
import assert from 'node:assert/strict';
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { COMMANDS } from '../../../Source/ClangdAssist/Commands';
import { applyEdits } from '../../../Source/ClangdAssist/Text/Edits';
import { DEFAULT_STYLE } from '../../../Source/ClangdAssist/Text/InitializerList';
import { Lines, Position, Range } from '../../../Source/Common/CppText';
import { FeatureResult, Host } from '../../../Source/ClangdAssist/Host';
import { Ui } from '../../../Source/ClangdAssist/Ui';
import { findClangd, StdioHost } from './StdioHost';

export const clangd = findClangd();
export const skip = clangd ? false : 'clangd 를 찾지 못했습니다(CLANGD_PATH)';
// 빌드가 함께 돌면 clangd 를 여러 번 띄우는 테스트가 1 분을 넘는다
export const options = { skip, timeout: 240000 };

export interface Project {
    host: StdioHost;
    root: string;
    uri: (file: string) => string;
    read: (file: string) => string;
    /** 남는 진단 오류가 없는지 새 clangd 로 본다 */
    check: (files: string[], allow?: (line: number) => boolean) => Promise<void>;
}

export async function withProject(files: Record<string, string>, body: (project: Project) => Promise<void>): Promise<void> {
    const root = mkdtempSync(join(tmpdir(), 'clangd-assist-'));
    for (const [name, text] of Object.entries(files)) {
        mkdirSync(dirname(join(root, name)), { recursive: true });
        writeFileSync(join(root, name), text);
    }
    const sources = Object.keys(files).filter(f => f.endsWith('.cpp'));
    writeFileSync(join(root, 'compile_commands.json'),
        JSON.stringify(sources.map(file => ({ directory: root, file, arguments: ['clang++', '-std=c++17', '-c', file] }))));
    const host = new StdioHost(clangd!, root);
    try {
        await host.start();
        // 첫 파일만 연다. 나머지(짝 .cpp)는 VS Code 처럼 기능이 색인에서 찾아 필요할 때 연다
        await host.open(host.uri(Object.keys(files)[0]));
        await host.waitForIndex();
        await body({
            host, root,
            uri: file => host.uri(file),
            read: file => readFileSync(join(root, file), 'utf8'),
            check: (names, allow) => assertNoErrors(root, names, allow),
        });
    } finally {
        await host.stop();
        rmSync(root, { recursive: true, force: true, maxRetries: 20, retryDelay: 100 });
    }
}

/**
 * clangd 는 연 문서의 헤더 색인을 진단 뒤에 따로 만들고 끝을 알리지 않는다(백그라운드 색인의 끝보다 늦을 수 있다).
 * 색인에 없다고 답하는 동안 다시 묻는다. 끝내 없으면 마지막 답을 준다.
 */
export async function onceIndexed(run: () => Promise<FeatureResult | undefined>): Promise<FeatureResult | undefined> {
    for (const end = Date.now() + 20000; ; await new Promise(resolve => setTimeout(resolve, 100))) {
        const result = await run();
        if (Date.now() > end || !/clangd 색인에 없습니다/.test(result?.message ?? '')) return result;
    }
}

/** 명령 표의 명령을 VS Code 가 부르듯 돌린다(표 → 기능 배선까지 본다). */
export function invoke(id: string, host: Host, uri: string, position: Position, ui: Ui, selection?: Range): Promise<FeatureResult | undefined> {
    const command = COMMANDS.find(c => c.id === id);
    assert.ok(command, id);
    return command.run({
        host, ui, uri, position, selection: selection ?? { start: position, end: position },
        style: { ...DEFAULT_STYLE, getterPrefix: 'get', setterPrefix: 'set' },
    });
}

export const at = (text: string, needle: string, offset = 0): Position => {
    const index = text.indexOf(needle);
    assert.ok(index >= 0, needle);
    return new Lines(text).positionAt(index + offset);
};

export const select = (text: string, needle: string): Range => ({ start: at(text, needle), end: at(text, needle, needle.length) });

export function write(result: FeatureResult): FeatureResult {
    for (const [uri, file] of result.edits) writeFileSync(fileURLToPath(uri), applyEdits(file.text, file.edits));
    return result;
}

/** 새 clangd 로 다시 읽어 오류 진단이 없는지 본다(돌던 clangd 는 옛 preamble 로 먼저 답할 수 있다). */
export async function assertNoErrors(root: string, files: string[], allow: (line: number) => boolean = () => false): Promise<void> {
    const host = new StdioHost(clangd!, root);
    try {
        await host.start();
        for (const file of files) {
            const errors = (await host.diagnose(host.uri(file))).filter(d => d.severity === 1 && !allow(d.range.start.line));
            assert.deepEqual(errors.map(d => `${file}:${d.range.start.line + 1} ${d.message}`), [], readFileSync(join(root, file), 'utf8'));
        }
    } finally {
        await host.stop();
    }
}
