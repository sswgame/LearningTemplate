// 통합 테스트의 공용 몫. 기능마다 창 하나에서 `<기능>Cases.ts` 의 run 이 돈다(`py -3 -m Scripts vscode-extension test --integration`).
// 작업 폴더는 `Fixture/` 의 사본이다. 더 필요한 파일은 각 테스트가 쓴다.
import assert from 'node:assert/strict';
import { writeFileSync } from 'node:fs';
import { join } from 'node:path';
import * as vscode from 'vscode';
import type { Feature } from '../../Source/Common/Feature';
import type { Api } from '../../Source/Extension';

export const getRoot = (): string => vscode.workspace.workspaceFolders![0].uri.fsPath;

/** 확장을 켜고 매니페스트의 명령이 모두 걸렸는지 본 뒤 기능을 준다. */
export async function activateFeature<T extends Feature>(prefix: string): Promise<T> {
    const extension = vscode.extensions.getExtension<Api>('sw-engine.engine-tools');
    assert.ok(extension, '확장이 올라왔다');
    const api = await extension.activate();
    const registered = new Set(await vscode.commands.getCommands(true));
    assert.deepEqual(extension.packageJSON.contributes.commands.map((c: { command: string }) => c.command).filter((id: string) => !registered.has(id)), [], '명령이 모두 걸렸다');
    return await api.getFeature(prefix) as T;
}

/** 확장 호스트의 오류는 부른 쪽 콘솔에 나오지 않아, 결과를 작업 폴더의 파일로 남기고 도구가 그것을 읽는다. */
export const makeRun = (check: () => Promise<string | void>) => async (): Promise<void> => {
    const resultPath = join(getRoot(), 'integration-result.txt');
    try {
        writeFileSync(resultPath, `PASS\n${await check() ?? ''}`);
    } catch (error) {
        writeFileSync(resultPath, `FAIL\n${error.stack ?? error}\n`);
        throw error;
    }
};
