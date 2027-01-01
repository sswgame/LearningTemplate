import { mkdirSync, mkdtempSync, realpathSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import type { TestContext } from 'node:test';

export function writeFiles(root: string, files: Record<string, string>): void {
    for (const [path, text] of Object.entries(files)) {
        mkdirSync(dirname(join(root, path)), { recursive: true });
        writeFileSync(join(root, path), text);
    }
}

/** 임시 폴더를 만들고 files(상대 경로 → 글)를 쓴다. 테스트가 끝나면 지운다. */
export function makeTempFolder(context: TestContext, files: Record<string, string> = {}): string {
    const root = realpathSync.native(mkdtempSync(join(tmpdir(), 'engine-tools-')));
    context.after(() => rmSync(root, { recursive: true, force: true, maxRetries: 10 }));
    writeFiles(root, files);
    return root;
}
