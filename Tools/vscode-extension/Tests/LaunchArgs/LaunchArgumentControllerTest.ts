/**
 * @file LaunchArgumentControllerTest.ts
 * @brief 컨트롤러 테스트입니다 — 초기화가 지면 사용자의 설정에 쓰지 않고 다시 시작할 수 있는가, 스캔이 겹쳐도 지금 프로필의 카탈로그가 남는가.
 */

import assert from 'node:assert/strict';
import * as fs from 'fs';
import * as path from 'path';
import { test, TestContext } from 'node:test';

import { mapSetting, debugSessionEmitter, configurationEmitter, makeUri } from '../Common/VscodeStub';
import { LaunchArgumentController } from '../../Source/LaunchArgs/LaunchArgumentController';
import { ScanCache } from '../../Source/LaunchArgs/ScanCache';
import { makeTempFolder } from '../Common/TempFolder';

const kProfile = {
    global_variable: { files: ['src/*.cc'], macros: ['CVAR'] },
    presets: [{ name: 'shared', arguments: ['-fog=0.1'] }],
};
const kSettingArgument = ['-fog=0.9'];

/** @brief 소스 하나 · 옛 상태 파일 · 설정이 있는 작업 폴더에서 @p body( controller, listWarning ) 를 돌립니다.  */
async function withController(context: TestContext, makeScanCache: (root: string) => ScanCache | null, body: (controller: LaunchArgumentController, listWarning: string[]) => Promise<void>): Promise<void> {
    const root = makeTempFolder(context, {
        'src/Fog.cc': 'CVAR( float, fog, 0.5, "f" );\nOTHER( float, rain, 0.5, "r" );\n',
        '.vscode/launchArgs.json': JSON.stringify({ format_version: 0, selection: { global_variable: { fog: { enabled: true, value: '0.1' } } } }),
    });
    mapSetting.clear();
    mapSetting.set('launchArgs.catalog', kProfile);
    mapSetting.set('cmake.debugConfig', { args: kSettingArgument.slice() });
    const listWarning: string[] = [];
    const logger = { info() {}, error() {}, warn: (text: string) => listWarning.push(text) };
    const controller = new LaunchArgumentController({ uri: makeUri(root) } as never, logger as never, makeScanCache(root));
    try {
        await body(controller, listWarning);
    } finally {
        controller.dispose();
        await controller.flush();
    }
}

const readArguments = (): string[] => (mapSetting.get('cmake.debugConfig') as { args: string[] }).args;
const listVariableName = (controller: LaunchArgumentController): string[] => controller.makeViewState(true).catalog!.listGlobalVariable.map((variable) => variable.name);

test('a failed start writes nothing, says so, and the next command starts again', async (context) => {
    let bBroken = true;
    const makeScanCache = (root: string): ScanCache => {
        const scanCache = new ScanCache(path.join(root, 'storage', 'Scan.json'), '1');
        const originalOpen = scanCache.open.bind(scanCache);
        scanCache.open = (...listArgument: Parameters<typeof originalOpen>) => (bBroken ? Promise.reject(new Error('scan broke')) : originalOpen(...listArgument));
        return scanCache;
    };
    await withController(context, makeScanCache, async (controller) => {
        await assert.rejects(controller.initialize(), /scan broke/);
        assert.ok(controller.makeViewState(false).listBanner.some((banner) => banner.level === 'error' && banner.text.includes('scan broke')));
        await assert.rejects(controller.makeLaunchPayload(), /scan broke/, 'a launch with stale arguments is refused');
        await controller.flush();
        assert.deepEqual(readArguments(), kSettingArgument, 'the arguments of the user are not replaced by the saved selection');

        bBroken = false;
        const [payload] = await Promise.all([controller.makeLaunchPayload(), controller.refresh()]);
        assert.deepEqual(payload.listArgument, kSettingArgument, 'the settings are read, not the saved selection');
        await controller.flush();
        assert.deepEqual(readArguments(), kSettingArgument);
        assert.equal(controller.makeViewState(false).listBanner.some((banner) => banner.text.includes('scan broke')), false);
    });
});

test('a scan cache that cannot be written is a warning, not a failed start', async (context) => {
    const fileSystem = { ...fs.promises, rename: () => Promise.reject(new Error('EPERM')) };
    await withController(context, (root) => new ScanCache(path.join(root, 'storage', 'Scan.json'), '1', fileSystem), async (controller, listWarning) => {
        await controller.initialize();
        assert.deepEqual(listVariableName(controller), ['fog']);
        assert.ok(listWarning.some((text) => text.includes('EPERM')));
    });
});

test('a profile that changes during the first scan ends with the catalog of the new profile', async (context) => {
    await withController(context, (root) => new ScanCache(path.join(root, 'storage', 'Scan.json'), '1'), async (controller) => {
        const initialization = controller.initialize();
        mapSetting.set('launchArgs.catalog', { global_variable: { files: ['src/*.cc'], macros: ['OTHER'] } });
        await Promise.all([initialization, controller.refresh(), controller.refresh()]);
        assert.deepEqual(listVariableName(controller), ['rain']);

        mapSetting.set('launchArgs.catalog', kProfile);
        configurationEmitter.fire({ affectsConfiguration: (key: string) => key === 'launchArgs.catalog' });
        await controller.refresh();
        assert.deepEqual(listVariableName(controller), ['fog']);
    });
});

test('loading a shared preset turns custom arguments and environment variables off and keeps them', async (context) => {
    await withController(context, () => null, async (controller) => {
        await controller.initialize();
        await controller.handleMessage({ type: 'addCustomArgument', text: '--mine=1' });
        await controller.handleMessage({ type: 'addEnvironment', name: 'MINE', value: 'x' });
        assert.equal(controller.loadPresetByName('shared', true), true);
        const { selection, commandLine } = controller.makeViewState(false);
        assert.deepEqual(commandLine.listArgument, ['-fog=0.1']);
        assert.deepEqual(selection.listCustomArgument, [{ text: '--mine=1', bEnabled: false }]);
        assert.deepEqual(selection.listEnvironment, [{ name: 'MINE', value: 'x', bEnabled: false }]);
    });
});

test('only a debug session that got the arguments records recent values', async (context) => {
    await withController(context, () => null, async (controller) => {
        await controller.initialize();
        for (const args of [undefined, ['manage.py'], '-fog=0.9'])
            debugSessionEmitter.fire({ configuration: { args } });
        assert.deepEqual(controller.makeViewState(false).mapRecentValue, {});
        debugSessionEmitter.fire({ configuration: { args: ['--first', '-fog=0.9'] } });
        assert.deepEqual(controller.makeViewState(false).mapRecentValue, { 'globalVariable:fog': ['0.9'] });
    });
});
