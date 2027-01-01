'use strict';

/**
 * @file LaunchArgsCases.js
 * @brief 실제 VS Code 확장 호스트 안에서 도는 통합 테스트입니다(`--extensionTestsPath`).
 * @details `py -3 -m Scripts vscode-extension test --integration Tools/launch-args` 가 임시 작업 폴더(`Fixture/` 사본 — 엔진과 무관한 프로필)를 만들고
 *          격리된 VS Code 를 띄워 이 파일의 `run()` 을 부릅니다. 보는 것:
 *          - 프로필대로 카탈로그가 만들어지는가(`--` 접두사 · 다른 매크로).
 *          - 값을 바꾸면 `.vscode/settings.json` 의 `cmake.debugConfig.args` 에 쓰이고 **주석과 다른 키가 남는가**.
 *          - 설정을 밖에서 고치면 선택으로 읽어 들이는가(모르는 글은 사용자 인자로).
 *          - 모두 끄면 `cmake.debugConfig` 키가 사라지는가.
 *          - package.json 의 명령이 모두 걸리는가, 웹뷰 단추가 이 확장의 명령만 부르는가.
 *          - 묻는 명령(값 고르기)이 대본대로 답하는 가짜 창으로 끝까지 도는가, 진짜 QuickPick 창이 뜨고 답을 돌려주는가.
 *          실패하면 던져서 VS Code 가 0 이 아닌 코드로 끝나게 합니다.
 */

const assert = require('node:assert/strict');
const fs = require('fs');
const path = require('path');
const vscode = require('vscode');

const { LaunchArgumentPicker } = require('../../Source/LaunchArgs/LaunchArgumentPicker');
const { QuickPickPrompt } = require('../../Source/LaunchArgs/QuickPickPrompt');

const kExtensionId = 'sw-engine.launch-args';

/**
 * @brief 대본대로 답하는 가짜 묻는 창입니다(`QuickPickPrompt` 자리). 답은 `(받은 목록, params) → 고른 것` 함수를 차례로 넣습니다.
 */
class ScriptedPrompt {
    constructor() {
        /** @brief 남은 답입니다. */
        this._listAnswer = [];
        /** @brief 지금까지 뜬 창입니다: `[{ type, title, listLabel }]`. */
        this.listAsked = [];
        /** @brief 지금까지 뜬 알림입니다. */
        this.listInformation = [];
    }

    queue(answer) {
        this._listAnswer.push(answer);
    }

    async _answer(type, listItem, params) {
        const listResolved = await listItem;
        this.listAsked.push({ type, title: params.title, listLabel: listResolved.map((item) => item.label) });
        assert.ok(this._listAnswer.length > 0, `unexpected ${type} prompt: ${params.title}`);
        return this._listAnswer.shift()(listResolved, params);
    }

    pickOne(listItem, params) {
        return this._answer('pickOne', listItem, params);
    }

    pickMany(listItem, params) {
        return this._answer('pickMany', listItem, params);
    }

    inputText(params) {
        return this._answer('inputText', [], params);
    }

    confirm(text) {
        return this._answer('confirm', [], { title: text });
    }

    showInformation(text) {
        this.listInformation.push(text);
    }
}

/** @brief 조건이 참이 될 때까지 기다립니다. 시한을 넘기면 던집니다. */
async function waitUntil(predicate, description, timeoutMs = 10000) {
    const startTime = Date.now();
    while (Date.now() - startTime < timeoutMs) {
        if (await predicate())
            return;
        await new Promise((resolve) => setTimeout(resolve, 50));
    }
    throw new Error(`timed out waiting for: ${description}`);
}

/** @brief 테스트 작업 폴더의 settings.json 글입니다. */
function readSettingsText() {
    const workspacePath = vscode.workspace.workspaceFolders[0].uri.fsPath;
    return fs.readFileSync(path.join(workspacePath, '.vscode', 'settings.json'), 'utf8');
}

/** @brief 통합 테스트 본체입니다. */
async function runChecks() {
    const extension = vscode.extensions.getExtension(kExtensionId);
    assert.ok(extension !== undefined, `${kExtensionId} is not loaded`);
    const api = await extension.activate();
    assert.ok(api !== undefined && api.controller !== undefined, 'activate() returned no controller');
    await api.initialization;
    const controller = api.controller;

    // 0) package.json 의 명령이 모두 걸려 있다(명령 → 컨트롤러의 같은 이름 메서드)
    const listRegisteredCommand = await vscode.commands.getCommands(true);
    for (const contribution of extension.packageJSON.contributes.commands)
        assert.ok(listRegisteredCommand.includes(contribution.command), `${contribution.command} is registered`);

    // 1) 카탈로그 — 엔진과 무관한 프로필(Fixture/profile.json)
    let state = controller.makeViewState(true);
    assert.deepEqual(state.catalog.listGlobalVariable.map((variable) => variable.name), ['fog_density', 'fog_map', 'fog_mode']);
    assert.deepEqual(state.catalog.listArgument.map((argument) => argument.name), ['USE_GL', 'USE_VK', 'WIDTH', 'LEVELS', 'VERBOSE']);
    assert.deepEqual([state.profile.listValueSourceGlobalVariable, state.profile.listValueSourceArgument], [['fog_map'], ['LEVELS']], 'the view learns which rows get a pick button');
    assert.deepEqual(state.listBanner.filter((banner) => banner.level !== 'info'), [], 'no banner expected on a clean fixture');

    // 2) 값을 바꾸면 cmake.debugConfig 에 쓰이고, 주석 · 다른 키는 남는다
    await controller.handleMessage({ type: 'setGlobalVariable', name: 'fog_density', value: '0.5' });
    await controller.handleMessage({ type: 'setExclusiveChoice', groupId: 'gpu', name: 'USE_VK' });
    await controller.handleMessage({ type: 'setArgument', name: 'WIDTH', value: '800' });
    await controller.handleMessage({ type: 'addEnvironment', name: 'FOG_LOG', value: '1' });
    await controller.flush();
    await waitUntil(() => readSettingsText().includes('--fog_density=0.5'), 'settings.json gets the argument');
    const settingsText = readSettingsText();
    assert.ok(settingsText.includes('// fixture comment that must survive'), 'comments in settings.json are preserved');
    assert.ok(settingsText.includes('"launchArgs.catalog"'), 'other settings are preserved');
    const debugConfig = vscode.workspace.getConfiguration('cmake').get('debugConfig');
    assert.deepEqual(debugConfig.args, ['--vk', '--width=800', '--fog_density=0.5']);
    assert.deepEqual(debugConfig.environment, [{ name: 'FOG_LOG', value: '1' }]);
    assert.equal(debugConfig.stopAtEntry, false, 'other debugConfig keys are preserved');

    // 3) 밖에서 고친 설정을 읽어 들인다
    await vscode.workspace.getConfiguration('cmake').update('debugConfig', { stopAtEntry: false, args: ['--fog_mode=A', '--gl', '--unknown-flag'] }, vscode.ConfigurationTarget.Workspace);
    await waitUntil(() => {
        const selection = controller.makeViewState(false).selection;
        return selection.globalVariable.fog_mode !== undefined && selection.globalVariable.fog_mode.bEnabled;
    }, 'external edit is imported');
    state = controller.makeViewState(false);
    assert.equal(state.selection.globalVariable.fog_density.bEnabled, false, 'a variable missing from the edited command line is off');
    assert.equal(state.selection.globalVariable.fog_density.value, '0.5', '... but keeps its value');
    assert.equal(state.selection.exclusiveChoice.gpu, 'USE_GL');
    assert.deepEqual(state.selection.listCustomArgument, [{ text: '--unknown-flag', bEnabled: true }]);

    // 4) 모두 끄면 cmake.debugConfig 에서 args 가 빠진다(다른 키만 남는다) — 웹뷰 단추의 길로 부른다(이 확장의 명령만 돈다)
    api.provider.handleMessage({ type: 'command', id: 'workbench.action.files.newUntitledFile' });
    api.provider.handleMessage({ type: 'command', id: 'launchArgs.disableAll', listArgument: [] });
    await waitUntil(() => controller.makeCommandLineSummary().argumentCount === 0, 'the view button runs the command');
    assert.deepEqual(vscode.workspace.textDocuments.filter((document) => document.isUntitled), [], 'a command that is not ours is not run from the view');
    await controller.flush();
    await waitUntil(() => {
        const value = vscode.workspace.getConfiguration('cmake').inspect('debugConfig').workspaceValue;
        return value !== undefined && value.args === undefined;
    }, 'args removed after disableAll');
    assert.deepEqual(vscode.workspace.getConfiguration('cmake').inspect('debugConfig').workspaceValue, { stopAtEntry: false });

    // 5) 프리셋 저장 · 불러오기 — 이름을 주는 명령으로(웹뷰의 단추가 타는 길). 공유 프리셋은 프로필에서 온다
    await controller.handleMessage({ type: 'setGlobalVariable', name: 'fog_mode', value: 'B' });
    await vscode.commands.executeCommand('launchArgs.savePreset', 'fog');
    await controller.disableAll();
    await vscode.commands.executeCommand('launchArgs.loadPreset', 'fog', false);
    await controller.flush();
    assert.deepEqual(vscode.workspace.getConfiguration('cmake').get('debugConfig').args, ['--fog_mode=B']);
    const stateFile = JSON.parse(fs.readFileSync(path.join(vscode.workspace.workspaceFolders[0].uri.fsPath, '.vscode', 'launchArgs.json'), 'utf8'));
    assert.equal(stateFile.format_version, 0);
    assert.deepEqual(stateFile.preset.map((preset) => preset.name), ['fog']);
    assert.deepEqual(controller.getPresetList().map((preset) => [preset.name, preset.bShared, preset.shellText]), [['fog', false, '--fog_mode=B'], ['vulkan wide', true, '--vk --width=1920 --unknown']]);

    // 6) 소스를 고치면 그 파일만 다시 읽어 카탈로그가 바뀐다
    const sourcePath = path.join(vscode.workspace.workspaceFolders[0].uri.fsPath, 'src', 'render', 'Fog.cc');
    fs.appendFileSync(sourcePath, '\nDEFINE_CVAR( fog_color, std::string, "white", "Fog color" );\n');
    await waitUntil(() => controller.makeViewState(true).catalog.listGlobalVariable.some((variable) => variable.name === 'fog_color'), 'catalog picks up a new definition');

    // 7) launch.json 구성 주입 — VS Code 가 실제 startDebugging 에서 '*' 공급자를 부르는가(CodeLLDB 가 없어 디버그 자체는 실패해도 된다)
    const listResolved = [];
    const originalResolve = api.injector.resolveDebugConfiguration.bind(api.injector);
    api.injector.resolveDebugConfiguration = async (folder, config) => {
        const resolved = await originalResolve(folder, config);
        listResolved.push(resolved);
        return resolved;
    };
    await controller.handleMessage({ type: 'addEnvironment', name: 'FOG_LOG', value: '2' });
    const launchConfig = { type: 'lldb', request: 'launch', name: 'Fixture (CodeLLDB)', program: 'C:/nowhere/app.exe', args: ['--keep'], env: { PATH: 'p' }, launchArgs: 'append' };
    await Promise.resolve(vscode.debug.startDebugging(vscode.workspace.workspaceFolders[0], launchConfig)).catch(() => false);
    await waitUntil(() => listResolved.length > 0, 'VS Code calls the debug configuration provider');
    assert.deepEqual(listResolved[0].args, ['--keep', '--fog_mode=B']);
    assert.deepEqual(listResolved[0].env, { PATH: 'p', FOG_LOG: '2' });
    assert.equal('launchArgs' in listResolved[0], false);
    const fromCmakeTools = await originalResolve(undefined, { type: 'lldb', name: 'Debug app', args: ['--x'], environment: [{ name: 'FOG_LOG', value: '2' }] });
    assert.deepEqual(fromCmakeTools.env, { FOG_LOG: '2' }, 'a CMake Tools environment array becomes CodeLLDB env');
    assert.deepEqual(fromCmakeTools.args, ['--x']);

    // 8) 값을 파일에서 고르기 — 묻는 창만 대본이고 흐름 · 컨트롤러 · 파일 걷기는 진짜다
    const prompt = new ScriptedPrompt();
    const picker = new LaunchArgumentPicker(controller, prompt);
    const readSelection = () => controller.makeViewState(false).selection;
    prompt.queue((listItem) => listItem.find((item) => item.label === 'field.map'));
    await picker.pickValue('globalVariable', 'fog_map');
    assert.deepEqual(prompt.listAsked[0].listLabel, ['cave.map', 'field.map'], 'candidates are the files of the value source, mapped to values');
    assert.deepEqual(readSelection().globalVariable.fog_map, { bEnabled: true, value: 'field.map' });

    prompt.queue((listItem) => listItem.filter((item) => item.label === 'lv/one.lvl' || item.label === 'lv/two.lvl'));
    await picker.pickValue('argument', 'LEVELS');
    assert.deepEqual(readSelection().argument.LEVELS, { bEnabled: true, value: 'lv/one.lvl;lv/two.lvl', spelling: 'levels' }, 'several picks are joined by the separator');
    prompt.queue((listItem) => {
        assert.deepEqual(listItem.filter((item) => item.bPicked).map((item) => item.label), ['lv/one.lvl', 'lv/two.lvl'], 'what is on is shown picked');
        return [];
    });
    await picker.pickValue('argument', 'LEVELS');
    assert.deepEqual(readSelection().argument.LEVELS, { bEnabled: false, value: 'lv/one.lvl;lv/two.lvl', spelling: 'levels' }, 'picking nothing takes it off the command line');

    prompt.queue((listItem, params) => {
        assert.equal(params.validateTypedValue('typed.map'), '');
        return { value: 'typed.map', bTyped: true };
    });
    await picker.pickValue('globalVariable', 'fog_map');
    assert.equal(readSelection().globalVariable.fog_map.value, 'typed.map', 'a typed value that is not a file is taken too');

    prompt.queue((listItem) => {
        assert.deepEqual(listItem.map((item) => [item.label, item.description]), [['--fog_map', 'Map'], ['--levels', 'Level']], 'without arguments the command asks which entry');
        return listItem[0];
    });
    prompt.queue(() => undefined);
    await picker.pickValue();
    assert.equal(readSelection().globalVariable.fog_map.value, 'typed.map', 'cancelling changes nothing');

    // 목록에서 고르기: 플래그는 켜고 끄고, 값 항목은 값 창으로, 묶음은 묶음 창으로 이어지고 Esc 까지 되풀이한다
    prompt.queue((listItem) => {
        assert.deepEqual(listItem.filter((item) => item.bEnabled).map((item) => item.text), ['--fog_map', '--fog_mode'], 'what is on comes first');
        return listItem.find((item) => item.text === '--width');
    });
    prompt.queue(() => ({ value: '1024', bTyped: true }));
    prompt.queue((listItem) => listItem.find((item) => item.text === 'GPU'));
    prompt.queue((listItem) => listItem.find((item) => item.label === 'USE_GL'));
    prompt.queue((listItem) => listItem.find((item) => item.text === '--verbose'));
    prompt.queue((listItem) => {
        assert.equal(readSelection().argument.VERBOSE.bEnabled, true, 'picking a flag turns it on without a second question');
        return listItem.find((item) => item.text === '--verbose');
    });
    prompt.queue(() => undefined);
    await picker.pickEntry();
    assert.deepEqual(readSelection().argument.WIDTH, { bEnabled: true, value: '1024', spelling: 'width' });
    assert.equal(readSelection().exclusiveChoice.gpu, 'USE_GL');
    assert.equal(readSelection().argument.VERBOSE.bEnabled, false, 'picking a flag that is on turns it off');
    await controller.flush();
    assert.deepEqual(vscode.workspace.getConfiguration('cmake').get('debugConfig').args, ['--gl', '--width=1024', '--fog_map=typed.map', '--fog_mode=B']);

    // 최근 값: 실행 · 디버그를 시작할 때 넘어가는 값을 적고, 다음 값 고르기의 앞줄과 상태 파일에 남는다
    await controller.makeLaunchPayload();
    assert.deepEqual(controller.makeViewState(false).mapRecentValue, { 'globalVariable:fog_map': ['typed.map'], 'argument:WIDTH': ['1024'] }, 'an enum (fog_mode) lists all its values anyway');
    prompt.queue((listItem) => {
        assert.deepEqual(listItem.slice(0, 3).map((item) => [item.label, item.description]), [['typed.map', '지금 값 · 최근'], ['cave.map', ''], ['field.map', '']]);
        return listItem.find((item) => item.label === 'cave.map');
    });
    await picker.pickValue('globalVariable', 'fog_map');
    await controller.makeLaunchPayload();
    await controller.flush();
    const recentFile = JSON.parse(fs.readFileSync(path.join(vscode.workspace.workspaceFolders[0].uri.fsPath, '.vscode', 'launchArgs.json'), 'utf8'));
    assert.deepEqual(recentFile.recent_value['globalVariable:fog_map'], ['cave.map', 'typed.map'], 'the newest value comes first and is saved');

    // 프리셋 명령을 이름 없이(팔레트): 목록에서 묻고, 공유 프리셋은 명령줄로 읽어 들이고, 지우기는 내 프리셋만 확인을 받고 지운다
    prompt.queue((listItem) => {
        assert.deepEqual(listItem.map((item) => [item.label, item.description, item.detail]), [['fog', '', '--fog_mode=B'], ['vulkan wide', '공유 · Vulkan at 1920', '--vk --width=1920 --unknown']]);
        return listItem[1];
    });
    await picker.loadPreset();
    assert.equal(readSelection().exclusiveChoice.gpu, 'USE_VK');
    assert.deepEqual(readSelection().argument.WIDTH, { bEnabled: true, value: '1920', spelling: 'width' });
    assert.deepEqual(readSelection().listCustomArgument.filter((item) => item.bEnabled), [{ text: '--unknown', bEnabled: true }], 'text the catalog does not know stays a custom argument');
    assert.deepEqual(readSelection().globalVariable.fog_map, { bEnabled: false, value: 'cave.map' }, 'what a shared preset does not name is turned off and keeps its value');
    prompt.queue(() => ' wide ');
    await picker.savePreset();
    prompt.queue((listItem) => {
        assert.deepEqual(listItem.map((item) => item.label), ['fog', 'wide'], 'only my presets are offered for deletion');
        return listItem[0];
    });
    prompt.queue(() => true);
    await picker.deletePreset();
    assert.deepEqual(controller.getPresetList().map((preset) => preset.name), ['wide', 'vulkan wide']);
    assert.equal(prompt.listAsked[prompt.listAsked.length - 1].type, 'confirm', 'deleting asks first');

    // 9) 진짜 묻는 창(QuickPickPrompt): 뜨고, 받아들이면 그 원소를 돌려주고, 닫으면 undefined 다
    const realPrompt = new QuickPickPrompt();
    const acceptAfterShown = async (command) => {
        await new Promise((resolve) => setTimeout(resolve, 500));
        await vscode.commands.executeCommand(command);
    };
    const pendingOne = realPrompt.pickOne(Promise.resolve([{ label: 'first', payload: 1 }, { label: 'second', payload: 2 }]), { title: 'pick one', placeholder: '' });
    await acceptAfterShown('workbench.action.acceptSelectedQuickOpenItem');
    assert.equal((await pendingOne).payload, 1, 'the picked element comes back as it was given');
    const pendingMany = realPrompt.pickMany([{ label: 'a', bPicked: true }, { label: 'b' }], { title: 'pick many', placeholder: '' });
    await acceptAfterShown('workbench.action.acceptSelectedQuickOpenItem');
    assert.deepEqual((await pendingMany).map((item) => item.label), ['a'], 'elements marked picked start selected');
    const pendingClosed = realPrompt.pickOne([{ label: 'first' }], { title: 'closed', placeholder: '' });
    await acceptAfterShown('workbench.action.closeQuickOpen');
    assert.equal(await pendingClosed, undefined);

    // 글을 친 뒤의 Enter: 파일 · 열거자는 거른 후보가, 숫자는 친 값이 이긴다. 줄의 순서는 VS Code 가 거르고 정렬한 뒤에 정해져 진짜 창으로만 볼 수 있다
    const typeAndAccept = async (listLabel, typedText, bTypedValueFirst) => {
        const originalCreate = vscode.window.createQuickPick;
        let quickPick;
        vscode.window.createQuickPick = () => {
            quickPick = originalCreate();
            return quickPick;
        };
        let pending;
        try {
            pending = realPrompt.pickOne(listLabel.map((label) => ({ label, value: label })), { title: 'type', placeholder: '', validateTypedValue: () => '', bTypedValueFirst });
        } finally {
            vscode.window.createQuickPick = originalCreate;
        }
        await new Promise((resolve) => setTimeout(resolve, 300));
        quickPick.value = typedText;
        await waitUntil(() => quickPick.items.some((item) => item.bTyped === true), 'the typed value is offered');
        await acceptAfterShown('workbench.action.acceptSelectedQuickOpenItem');
        return (await pending).value;
    };
    const listScenario = ['dev/Fog.scenario.xml', 'dev/HubWalk.scenario.xml'];
    assert.equal(await typeAndAccept(listScenario, 'hub', false), 'dev/HubWalk.scenario.xml', 'Enter takes the file the text filters to');
    assert.equal(await typeAndAccept(listScenario, 'zzz-new', false), 'zzz-new', 'text no file matches is taken as typed');
    assert.equal(await typeAndAccept(['Default', 'Deferred'], 'defer', false), 'Deferred');
    assert.equal(await typeAndAccept(['800', '640'], '64', true), '64', 'a number is taken as typed');
    assert.equal(await typeAndAccept(['800', '640'], '80', true), '80');
    await assert.rejects(realPrompt.pickOne(Promise.reject(new Error('walk failed')), { title: 'failed', placeholder: '' }), /walk failed/);
}

/** @brief 결과(PASS, 또는 FAIL 과 오류)를 작업 폴더의 integration-result.txt 에 남깁니다 — 확장 호스트의 오류는 부른 쪽 콘솔에 나오지 않아 도구가 이 파일을 출력한다. */
async function run() {
    const resultPath = path.join(vscode.workspace.workspaceFolders[0].uri.fsPath, 'integration-result.txt');
    try {
        await runChecks();
    } catch (error) {
        fs.writeFileSync(resultPath, `FAIL\n${error && error.stack ? error.stack : error}\n`);
        throw error;
    }
    fs.writeFileSync(resultPath, 'PASS\n');
}

module.exports = {
    run,
};
