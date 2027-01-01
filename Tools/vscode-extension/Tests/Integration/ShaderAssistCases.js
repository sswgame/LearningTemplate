'use strict';

/**
 * @file ShaderAssistCases.js
 * @brief 실제 VS Code 확장 호스트 안에서 도는 통합 테스트입니다(`--extensionTestsPath`).
 * @details `py -3 -m Scripts vscode-extension test --integration Tools/shader-assist` 가 빈 작업 폴더로 격리된 VS Code 를 띄워 이 파일의 `run()` 을 부릅니다.
 *          작업 폴더에 저장소의 진짜 설정 표 · 메시지 헤더와 작은 셰이더를 써 놓고 정의로 이동 · 호버 · 머티리얼 목록 · 자동 완성 · 저장할 때 진단 · 언어 서버 설정 쓰기를 봅니다.
 *          검사 명령은 보고를 쓰는 가짜 `Scripts` 입니다. 진짜 명령은 단위 테스트(ShaderCheckerTest.js)가 돌립니다.
 *          HLSL 언어 서버 확장(shader-validator)은 진짜를 함께 띄웁니다(`RequiredExtensions.json`). 변형 올리기 · 서버 다시 띄우기는 그 확장의 명령이라 대역으로는 볼 수 없습니다.
 */

const assert = require('node:assert/strict');
const fs = require('fs');
const path = require('path');
const vscode = require('vscode');

const kExtensionId = 'sw-engine.shader-assist';
const kRepositoryRoot = path.resolve(__dirname, '../../../../..');
const kShaderFolder = 'Content/engine/resource/shaders';

const kFakePlanPath = 'fake-plan.json';
/** @brief 가짜 `Scripts` 가 계획을 쓸 때마다 한 글자를 붙이는 파일입니다: 혼자 돌았으면 `w`, 다른 쓰기가 도는 중이었으면 `O` 입니다. */
const kPlanWriteLogPath = 'plan-writes.txt';
/** @brief 언어 서버가 보는 탐침 셰이더입니다. 계획의 define `SW_FAKE_PROBE` 의 값이 선언 없는 이름이라, 서버가 읽은 덮어쓰기 설정의 값이 오류 글에 나옵니다. include 뿌리가 안 들면 include 오류에서 멈춰 그 글이 없습니다. */
const kProbePath = 'Content/game/hub/resource/shaders/probe.hlsl';
const kProbeText = '#include "common/math.hlsli"\nfloat4 PSMain() : SV_Target\n{\n    return SW_FAKE_PROBE;\n}\n';
/** @brief 서버 확장이 진단에 붙이는 출처 이름입니다(shader-validator v2.1.1). */
const kServerDiagnosticSource = 'shader-language-server';

/** @brief 저장한 파일에 `BROKEN` 이 있으면 그 줄의 오류를, `NO_PLAN` 이 있으면 보고 없이 까닭을 냅니다. `--write-plan` 이면 작업 폴더의 `kFakePlanPath` 를 베끼고 `kPlanWriteLogPath` 에 적습니다. */
const kFakeScripts = `import json, os, sys, time
from pathlib import Path
sys.stdout.reconfigure(encoding="utf-8")
arguments = sys.argv[2:]
if "--write-plan" in arguments:
    try:
        open("plan-writing.lock", "x").close()
        mark = "w"
    except FileExistsError:
        mark = "O"
    with open(${JSON.stringify(kPlanWriteLogPath)}, "a") as stream:
        stream.write(mark)
    time.sleep(0.3)
    Path(arguments[arguments.index("--write-plan") + 1]).write_text(Path(${JSON.stringify(kFakePlanPath)}).read_text(encoding="utf-8"), encoding="utf-8")
    if mark == "w":
        os.remove("plan-writing.lock")
    sys.exit(0)
files = arguments[arguments.index("--files") + 1:arguments.index("--report")]
rows = []
for file in files:
    for number, line in enumerate(Path(file).read_text(encoding="utf-8").splitlines(), 1):
        if "NO_PLAN" in line:
            print("[shader-syntax-check] App 이 없다")
            sys.exit(2)
        if "BROKEN" in line:
            rows.append({"source": file, "path": file, "line": number, "column": line.index("BROKEN") + 1, "severity": "error", "message": "X3004: undeclared", "variants": ["[dx11] PSMain (ps)", "[vk] PSMain (ps)"]})
Path(arguments[arguments.index("--report") + 1]).write_text(json.dumps({"sources": files, "unreached": [], "diagnostics": rows}), encoding="utf-8")
`;

function getRoot() {
    return vscode.workspace.workspaceFolders[0].uri.fsPath;
}

function writeFile(relativePath, text) {
    fs.mkdirSync(path.dirname(path.join(getRoot(), relativePath)), { recursive: true });
    fs.writeFileSync(path.join(getRoot(), relativePath), text);
}

/** @brief 가짜 `Scripts` 가 `--write-plan` 에 베낄 컴파일 계획을 씁니다(칸은 C++ `ShaderBatchCooker::writeCompilePlan` 과 같다). @p probeValue 는 `SW_FAKE_PROBE` 의 값입니다. */
function writeFakePlan(probeValue) {
    writeFile(kFakePlanPath, JSON.stringify({
        includeRoots: ['engine/resource/shaders'], engineDefines: ['SW_FAKE_ENGINE=3', `SW_FAKE_PROBE=${probeValue}`], pixelStage: 'ps', stages: { ps: { macro: 'SW_SHADER_STAGE_PIXEL', entry: 'PSMain' } },
        formats: { dx12: { ps: ['dxc', '-T', 'ps_6_6', '-D', 'DX12=1'] } }, formatDefines: { dx12: [] },
        requests: [{ source: 'game/shaders/use.hlsl', entry: '', stage: 'ps', defines: ['SW_PASS_FAKE=1'], formats: ['dx12'] }],
    }));
}

/** @brief 조건이 참이 될 때까지 기다립니다. 시한을 넘기면 던집니다. */
async function waitUntil(predicate, description, timeoutMs = 15000) {
    const startTime = Date.now();
    while (Date.now() - startTime < timeoutMs) {
        if (await predicate())
            return;
        await new Promise((resolve) => setTimeout(resolve, 50));
    }
    throw new Error(`기다리다 시한을 넘겼다: ${description}`);
}

async function runChecks() {
    for (const copiedPath of ['Config/Build/ContentFolders.json', 'Config/Dev/AssetIdentity.json', 'Source/Engine/Base/EngineConstants.h', `${kShaderFolder}/gpu/gpu_message.hlsli`, `${kShaderFolder}/shared/gpu/gpu_message_ids.h`])
        writeFile(copiedPath, fs.readFileSync(path.join(kRepositoryRoot, copiedPath), 'utf8'));
    writeFile('Scripts/__main__.py', kFakeScripts);
    writeFile('.vscode/settings.json', JSON.stringify({ 'shader-validator.configOverride': '${workspaceFolder}/made/config.json' }));
    writeFile(`${kShaderFolder}/common/math.hlsli`, '/** @brief Halves it. */\n#define SW_HALF( x ) ( ( x ) * 0.5f )\nstruct MathUtil\n{\n    static float twice( float x );\n};\nstatic float MathUtil::twice( float x )\n{\n    return x * 2.0f;\n}\n');
    writeFile('Content/game/hub/resource/shaders/use.hlsl', '#include "common/math.hlsli"\n#include "gone.hlsli"\nfloat4 PSMain() : SV_Target\n{\n    return SW_HALF( MathUtil::twice( 1.0f ) );\n}\n\n');

    writeFile('Source/Engine/Rendering/Pass.h', 'const utf8* kPass = "SW_PASS_FAKE";\n');
    writeFile('Source/Dev/Tools/Material/Graph.cpp', '\n');
    writeFile('Content/engine/resource/shaders/usage.hlsl', '#if defined( MATERIAL_FAKE )\n#endif\n#if SW_PASS_FAKE\n#endif\n');
    writeFile('Content/engine/resource/materials/base.material', '<MaterialDef surfaceModel="Lit">\n\t<_permutations>\n\t\t<_alwaysDefines>\n\t\t\t<item>MATERIAL_FAKE</item>\n\t\t</_alwaysDefines>\n\t</_permutations>\n</MaterialDef>\n');
    writeFile('Content/engine/resource/materials/base.material.meta', `<AssetMeta _guid="${'a'.repeat(32)}" />`);
    writeFile('Content/game/hub/resource/materials/child.material', `<MaterialDef _base="guid:${'a'.repeat(32)}" />\n`);
    writeFile(kProbePath, kProbeText);
    writeFakePlan('probeFirst');
    // 서버 설정 쓰기가 덮어쓰기 파일의 자리를 작업 폴더 설정에서 읽으므로 셰이더를 열기 전에 기다린다.
    await waitUntil(() => vscode.workspace.getConfiguration('shader-validator').get('configOverride', '') !== '', '작업 폴더 설정을 읽는다');

    const extension = vscode.extensions.getExtension(kExtensionId);
    assert.ok(extension, `${kExtensionId} 가 올라왔다`);
    const document = await vscode.workspace.openTextDocument(path.join(getRoot(), 'Content/game/hub/resource/shaders/use.hlsl'));
    const editor = await vscode.window.showTextDocument(document);
    await waitUntil(() => extension.isActive, 'HLSL 파일을 열면 켜진다');
    assert.ok((await vscode.commands.getCommands(true)).includes('shaderAssist.showOutput'), '명령이 걸렸다');

    // 0) 덮어쓰기 파일이 없는 저장소는 셰이더를 열 때 서버 설정을 저절로 쓴다. 그 쓰기가 도는 중에 명령을 부르면 겹치지 않고 뒤이어 돈다
    //    (겹치면 서버 확장의 다시 띄우기가 겹쳐 같은 진단이 두 번씩 더 나온다).
    const readPlanWrites = () => fs.readFileSync(path.join(getRoot(), kPlanWriteLogPath), 'utf8');
    await vscode.commands.executeCommand('shaderAssist.updateServerConfig');
    assert.equal(readPlanWrites(), 'ww', '저절로 한 번, 명령으로 한 번 쓰고 겹치지 않는다');

    // 1) 정의로 이동 — include 는 파일로, 매크로와 멤버 함수는 정의 줄로. F12 명령은 OS 포커스가 없는 창에서 아무 일도 하지 않아 제공자를 묻는다.
    const readDefinition = async (line, needle) => (await vscode.commands.executeCommand('vscode.executeDefinitionProvider', document.uri, new vscode.Position(line, document.lineAt(line).text.indexOf(needle) + 1)))
        .map((link) => `${path.basename((link.targetUri || link.uri).fsPath)}:${(link.targetRange || link.range).start.line}`);
    assert.deepEqual([await readDefinition(0, 'common/'), await readDefinition(1, 'gone'), await readDefinition(4, 'SW_HALF'), await readDefinition(4, 'twice'), await readDefinition(4, 'return')],
        [['math.hlsli:0'], [], ['math.hlsli:1'], ['math.hlsli:6'], []]);

    // 2) 호버 — 선언의 원문과 위 주석, 찾지 못한 include
    const readHover = async (line, needle) => (await vscode.commands.executeCommand('vscode.executeHoverProvider', document.uri, new vscode.Position(line, document.lineAt(line).text.indexOf(needle) + 1)))
        .flatMap((hover) => hover.contents.map((content) => content.value)).join('\n');
    const macroHover = await readHover(4, 'SW_HALF');
    assert.ok(macroHover.includes('#define SW_HALF( x )') && macroHover.includes('Halves') && macroHover.includes('math.hlsli:2'), macroHover);
    assert.ok((await readHover(1, 'gone')).includes('Include not found'));

    // 3) 저장하지 않은 글도 따라간다
    await editor.edit((edit) => edit.insert(new vscode.Position(0, 0), '#define SW_LOCAL 1\n#if SW_LOCAL\n#endif\n'));
    assert.deepEqual(await readDefinition(1, 'SW_LOCAL'), ['use.hlsl:0']);
    await vscode.commands.executeCommand('undo');

    // 4) 자동 완성
    const completion = await vscode.commands.executeCommand('vscode.executeCompletionItemProvider', document.uri, new vscode.Position(6, 0));
    const item = completion.items.find(({ label }) => (label.label || label) === 'SW_GPU_CHECKS_BEGIN');
    assert.ok(item !== undefined && item.insertText.value.includes('SW_GPU_CHECKS_END'), '메시지 매크로 조각이 나온다');

    // 5) 저장할 때 진단 — 오류 줄, 고치면 사라짐, 검사하지 못하면 앞 진단을 두고 상태만 바꾼다
    const readDiagnostics = () => vscode.languages.getDiagnostics(document.uri).filter(({ source }) => source === 'shader-syntax-check').map(({ range, severity, message }) => [range.start.line, range.start.character, severity, message]);
    const replaceLast = async (text) => {
        await editor.edit((edit) => edit.replace(new vscode.Range(6, 0, 6, document.lineAt(6).text.length), text));
        assert.ok(await document.save(), '저장된다');
    };
    const expected = [[6, 3, vscode.DiagnosticSeverity.Error, 'X3004: undeclared\n[dx11] PSMain (ps) and 1 more']];
    await replaceLast('// BROKEN');
    await waitUntil(() => readDiagnostics().length === 1, '저장하면 오류가 나온다');
    assert.deepEqual(readDiagnostics(), expected);
    const controller = extension.exports;
    await replaceLast('// NO_PLAN');
    await waitUntil(() => controller.getStatusText().includes('not checked'), '계획이 없으면 검사하지 못했다고 보인다');
    assert.deepEqual(readDiagnostics(), expected);
    await replaceLast('// fixed');
    await waitUntil(() => readDiagnostics().length === 0 && controller.getStatusText() === '$(check) Shader', '고치면 사라진다');

    // 6) 매크로를 켜는 머티리얼 — 호버의 수와 링크, 목록에서 고르면 켠 줄을 연다. 머티리얼이 정하지 않으면 정하는 곳, 머티리얼이 바뀌면 다시 센다
    const usageDocument = await vscode.workspace.openTextDocument(path.join(getRoot(), 'Content/engine/resource/shaders/usage.hlsl'));
    const readUsageHover = async (line) => (await vscode.commands.executeCommand('vscode.executeHoverProvider', usageDocument.uri, new vscode.Position(line, usageDocument.lineAt(line).text.search(/MATERIAL_|SW_/) + 1)))
        .flatMap((hover) => hover.contents.map((content) => content.value.replace(/\\|&nbsp;/g, (match) => (match === '&nbsp;' ? ' ' : '')))).join('\n');
    const materialHover = await readUsageHover(0);
    assert.ok(materialHover.includes('Set by 2 materials (1 direct, 1 inherited)') && materialHover.includes('(command:shaderAssist.showMaterials?'), materialHover);
    const passHover = await readUsageHover(2);
    assert.ok(passHover.includes('Not set by a material') && passHover.includes('Source/Engine/Rendering/Pass.h:1'), passHover);
    const [query] = JSON.parse(decodeURIComponent(/\(command:shaderAssist\.showMaterials\?([^)]*)\)/.exec(materialHover)[1]));
    const showing = vscode.commands.executeCommand('shaderAssist.showMaterials', query);
    await waitUntil(async () => {
        await vscode.commands.executeCommand('workbench.action.acceptSelectedQuickOpenItem');
        return path.basename(vscode.window.activeTextEditor.document.fileName) === 'base.material';
    }, '목록에서 고르면 머티리얼이 열린다');
    await showing;
    assert.equal(vscode.window.activeTextEditor.selection.active.line, 3);
    writeFile('Content/game/hub/resource/materials/second.material', `<MaterialDef _base="guid:${'a'.repeat(32)}" />\n`);
    await waitUntil(async () => (await readUsageHover(0)).includes('2 inherited'), '머티리얼을 더하면 수가 는다');

    // 7) 언어 서버 설정 — 명령은 작업 폴더 설정이 가리키는 자리에 계획에서 만든 두 파일을 쓰고, 변형 목록을 올린 뒤 서버를 다시 띄운다.
    //    서버는 덮어쓰기 파일을 뜰 때만 읽으므로, 계획을 바꾸고 명령을 돌린 뒤 탐침의 오류 글이 새 값이면 다시 뜬 것이다.
    //    올린 변형 목록은 서버 확장이 밖에 내주지 않아 읽지 못한다. 올리는 명령이 지면 그 뒤의 다시 띄우기가 돌지 않아 기다림이 진다.
    const probeDocument = await vscode.workspace.openTextDocument(path.join(getRoot(), kProbePath));
    await vscode.window.showTextDocument(probeDocument);
    const waitServerSees = (probeValue, description) => waitUntil(() => vscode.languages.getDiagnostics(probeDocument.uri)
        .some(({ source, message }) => source === kServerDiagnosticSource && message.includes(`'${probeValue}'`)), description);
    await waitServerSees('probeFirst', '서버가 처음 쓴 덮어쓰기 설정으로 본다');
    const readMade = (name) => JSON.parse(fs.readFileSync(path.join(getRoot(), 'made', name), 'utf8'));
    const override = readMade('config.json');
    assert.deepEqual([override.includes, override.defines, override.stageDefine],
        [[path.join(getRoot(), kShaderFolder)], { SW_FAKE_ENGINE: '3', SW_FAKE_PROBE: 'probeFirst', DX12: '1' }, { fragment: { SW_SHADER_STAGE_PIXEL: '1' } }]);
    assert.deepEqual(readMade('variants.json'), [{ uri: document.uri.fsPath, variants: [{ name: 'PSMain', stage: 'fragment', defines: { SW_PASS_FAKE: '1' }, includes: [path.dirname(document.uri.fsPath)] }] }]);
    writeFakePlan('probeSecond');
    // 같은 때 건 쓰기 둘은 하나로 합쳐진다(새 저장소에서 명령이 저장소를 처음 물으면 저절로 도는 쓰기와 명령이 함께 걸린다).
    await Promise.all([controller.updateServerConfig(), controller.updateServerConfig()]);
    assert.deepEqual([readPlanWrites(), readMade('config.json').defines.SW_FAKE_PROBE], ['www', 'probeSecond']);
    await waitServerSees('probeSecond', '명령을 다시 돌리면 변형 목록을 올리고 서버를 다시 띄워, 서버가 새 덮어쓰기 설정으로 본다');
}

/** @brief 결과(PASS, 또는 FAIL 과 오류)를 작업 폴더의 integration-result.txt 에 남깁니다 — 확장 호스트의 오류는 부른 쪽 콘솔에 나오지 않아 도구가 이 파일을 출력한다. */
async function run() {
    const resultPath = path.join(getRoot(), 'integration-result.txt');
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
