'use strict';

/**
 * @file CatalogScannerTest.js
 * @brief `CatalogProfile` · `CatalogScanner` 테스트입니다.
 * @details 셋을 봅니다.
 *          - 엔진과 무관한 프로필(다른 매크로 이름 · 인자 순서 · `--` 접두사)로도 같은 일을 하는가 — 확장은 특정 프로젝트를 모른다.
 *          - 이 확장이 들어 있는 실제 저장소를 `Profiles/SwEngine.json` 으로 읽어, 매크로 호출 수와 카탈로그 수가 같은가.
 *          - 파일 하나를 다시 읽는 경로.
 */

const assert = require('node:assert/strict');
const fs = require('fs');
const os = require('os');
const path = require('path');
const test = require('node:test');

const CatalogProfile = require('../Source/CatalogProfile');
const { CatalogScanner, parseSourceText, parseArgumentText, ValueType, kGeneralGroup } = require('../Source/CatalogScanner');
const LaunchArgumentUtil = require('../Source/LaunchArgumentUtil');
const ValueSource = require('../Source/ValueSource');

const { EntryType } = LaunchArgumentUtil;

const kRepositoryRoot = path.resolve(__dirname, '..', '..', '..');
const kSwProfilePath = path.resolve(__dirname, '..', 'Profiles', 'SwEngine.json');

/** @brief 엔진과 무관한 가상 프로젝트의 프로필입니다(인자 순서가 다르다). */
function makeForeignProfile() {
    return CatalogProfile.normalizeProfile({
        global_variable: {
            files: ['src/**/*.cc'],
            macros: [{ name: 'DEFINE_CVAR', tag: '' }, { name: 'DEFINE_DEV_CVAR', tag: 'dev' }],
            argument_index: { name: 0, type: 1, default_value: 2, description: 3 },
            type_map: { 'std::string': 'string' },
        },
        argument: {
            files: ['src/flags.inc'],
            macro: 'FLAG',
            argument_index: { name: 0, default_value: 2, spelling_start: 1 },
            exclusive_groups: [{ id: 'gpu', label: 'GPU', arguments: ['USE_GL', 'USE_VK'] }],
        },
        command_line: { prefix: '--', separator: '=' },
        module: { root: 'src', variant_folders: [{ folder: 'plugins', cache_variable: 'APP_PLUGIN' }] },
    });
}

test('a foreign profile reads its own macros, argument order and exclusive group', () => {
    const profile = makeForeignProfile();
    const source = parseSourceText('src/plugins/Fog/Fog.cc', 'DEFINE_DEV_CVAR( fog_density, float, 0.25, "Fog" );\nenum class Mode { A, B };\nDEFINE_CVAR( fog_mode, Mode, Mode::B, "M" );', profile);
    assert.deepEqual(source.globalVariables.map((variable) => [variable.name, variable.valueType, variable.tag, variable.moduleName, variable.variantName, variable.variantCacheVariable]), [
        ['fog_density', ValueType.Float, 'dev', 'plugins', 'Fog', 'APP_PLUGIN'],
        ['fog_mode', ValueType.Enum, '', 'plugins', 'Fog', 'APP_PLUGIN'],
    ]);
    const argument = parseArgumentText('src/flags.inc', 'FLAG( USE_GL, "gl", false )\nFLAG( USE_VK, "vk", false )\nFLAG( WIDTH, "width", 640 )', profile, new Map());
    assert.deepEqual(argument.argumentList.map((item) => [item.name, item.spellings[0], item.valueType]), [
        ['USE_GL', 'gl', ValueType.Boolean],
        ['USE_VK', 'vk', ValueType.Boolean],
        ['WIDTH', 'width', ValueType.Integer],
    ]);
});

test('a type written without its namespace maps through type_map, and an ambiguous tail does not', () => {
    const profile = CatalogProfile.normalizeProfile({
        global_variable: { files: ['src/**/*.cc'], macros: ['CVAR'], type_map: { 'app::Text': 'string', 'a::Size': 'int', 'b::Size': 'float' } },
    });
    const source = parseSourceText('src/A.cc', 'CVAR( Text, title, "", "t" );\nCVAR( app::Text, name, "", "n" );\nCVAR( Size, size, 0, "s" );', profile);
    assert.deepEqual(source.globalVariables.map((variable) => [variable.name, variable.valueType]), [
        ['title', ValueType.String],
        ['name', ValueType.String],
        ['size', ValueType.Enum],
    ]);
    assert.equal(CatalogProfile.findValueType(profile.globalVariable.typeMap, 'Unknown'), null);
});

test('an argument sample that constructs a listed string type is a string argument', () => {
    const profile = CatalogProfile.normalizeProfile({
        argument: { files: ['flags.inc'], macro: 'FLAG', argument_index: { name: 0, default_value: 1, spelling_start: 2 }, string_types: ['app::DiskPath'] },
    });
    const text = [
        'FLAG( IN_FILE, DiskPath{}, "in" )',
        'FLAG( OUT_DIR, DiskPath::makeOutput( "Out" ), "out-dir" )',
        'FLAG( QUALIFIED, app::DiskPath::makeOutput( kFolder ), "qualified" )',
        'FLAG( OTHER, Other{}, "other" )',
    ].join('\n');
    const argument = parseArgumentText('flags.inc', text, profile, new Map());
    assert.deepEqual(argument.argumentList.map((item) => [item.name, item.valueType, item.defaultText]), [
        ['IN_FILE', ValueType.String, ''],
        ['OUT_DIR', ValueType.String, ''],
        ['QUALIFIED', ValueType.String, ''],
    ]);
    assert.deepEqual(argument.problems, ['flags.inc:4: cannot read OTHER (spelling or default value)']);
});

test('an enum variable written with its namespace finds the enum definition', async () => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), 'launch-args-'));
    try {
        fs.mkdirSync(path.join(root, 'src'), { recursive: true });
        fs.writeFileSync(path.join(root, 'src', 'Mode.cc'), 'namespace app { enum class Mode { A, B }; }\nDEFINE_CVAR( mode, app::Mode, app::Mode::B, "m" );\n');
        fs.writeFileSync(path.join(root, 'src', 'flags.inc'), 'FLAG( USE_GL, "gl", false )\nFLAG( USE_VK, "vk", false )\n');
        const scanner = new CatalogScanner(root, makeForeignProfile());
        await scanner.scanAll();
        const catalog = scanner.makeCatalog();
        assert.deepEqual(catalog.problems, []);
        assert.deepEqual([catalog.globalVariables[0].valueType, catalog.globalVariables[0].enumeratorList, catalog.globalVariables[0].defaultText], [ValueType.Enum, ['A', 'B'], 'B']);
    } finally {
        fs.rmSync(root, { recursive: true, force: true });
    }
});

test('an empty profile scans nothing and reports no problem', async () => {
    const profile = CatalogProfile.makeEmptyProfile();
    assert.equal(CatalogProfile.hasCatalogSource(profile), false);
    const scanner = new CatalogScanner(kRepositoryRoot, profile);
    await scanner.scanAll();
    const catalog = scanner.makeCatalog();
    assert.deepEqual([catalog.globalVariables.length, catalog.argumentList.length, catalog.problems.length], [0, 0, 0]);
});

test('a broken profile field is reported instead of silently ignored', () => {
    const profile = CatalogProfile.normalizeProfile({ global_variable: { type_map: { foo: 'number' } }, rules: [{ message: 'x' }] });
    assert.deepEqual(profile.problems, ['global_variable.type_map.foo: must be one of bool, int, float, string, enum', 'rules[0]: "level" is required']);
    assert.deepEqual(profile.ruleList, [], 'the broken rule is dropped');
});

test('the profile is checked against ProfileSchema.json: a key the schema does not list is a problem', () => {
    const profile = CatalogProfile.normalizeProfile({
        $schema: './ProfileSchema.json',
        name: 7,
        argument: { empty_string_types: ['OldName'], argument_index: { name: -1 }, exclusive_groups: [{ id: '' }] },
        global_variable: { macros: ['PLAIN', { name: 'TAGGED', tag: 't' }, { tag: 'no name' }, 3] },
        mistyped_section: {},
    });
    assert.deepEqual(profile.problems, [
        'name: must be a string',
        'argument.empty_string_types: unknown key',
        'argument.argument_index.name: must be at least 0',
        'argument.exclusive_groups[0].id: must not be empty',
        'global_variable.macros[2]: does not match any allowed form',
        'global_variable.macros[3]: does not match any allowed form',
        'mistyped_section: unknown key',
    ]);
    assert.deepEqual(profile.globalVariable.macroList.map((macro) => macro.name), ['PLAIN', 'TAGGED'], 'what is well formed is still read');
    assert.deepEqual(CatalogProfile.normalizeProfile('not an object').problems, [], 'no profile is the empty profile');
});

test('shared presets are read from the profile; one without a name or arguments is reported', () => {
    const profile = CatalogProfile.normalizeProfile({
        presets: [
            { name: ' editor ', description: 'd', arguments: ['-EnableEditor', 3, ''], environment: [{ name: 'A', value: '1' }, { value: 'no name' }] },
            { name: 'no arguments' },
            { arguments: ['-x'] },
        ],
    });
    assert.deepEqual(profile.presetList, [{ name: 'editor', description: 'd', argumentList: ['-EnableEditor'], environments: [{ name: 'A', value: '1' }] }]);
    assert.deepEqual(profile.problems, [
        'presets[0].arguments[1]: must be a string',
        'presets[0].environment[1]: "name" is required',
        'presets[1]: "arguments" is required',
        'presets[2]: "name" is required',
    ]);
    assert.deepEqual(CatalogProfile.makeEmptyProfile().presetList, []);
});

test('the SW profile on this repository: every macro call under Source is in the catalog', async () => {
    const loaded = CatalogProfile.loadProfile(kSwProfilePath, kRepositoryRoot);
    assert.equal(loaded.problem, '');
    assert.deepEqual(loaded.profile.problems, []);
    // 매크로 호출 수를 스캐너와 다른 방법(줄 단위 정규식)으로 센다 — 여러 줄 호출도 첫 줄은 한 줄이다.
    // 스캐너가 읽는 글을 그 자리에서 센다(69 MB 를 두 번 읽지 않는다). 폴더 걷기는 따로 해서 스캐너가 빠뜨린 파일이 없는지 본다.
    let expectedCount = 0;
    let readSourceCount = 0;
    const callRe = /^\s*SW_(?:TEST_)?GLOBAL_VARIABLE(?:_RANGE)?\s*\(\s*[A-Za-z_]/;
    const countingFileSystem = {
        readdir: (...args) => fs.promises.readdir(...args),
        readFile: async (filePath, encoding) => {
            const text = await fs.promises.readFile(filePath, encoding);
            if (/\.(cpp|h|inl)$/.test(filePath)) {
                readSourceCount += 1;
                for (const line of text.split('\n')) {
                    if (callRe.test(line))
                        expectedCount += 1;
                }
            }
            return text;
        },
    };
    const scanner = new CatalogScanner(kRepositoryRoot, loaded.profile, countingFileSystem);
    await scanner.scanAll();
    const catalog = scanner.makeCatalog();
    assert.deepEqual(catalog.problems, []);
    assert.equal(catalog.globalVariables.length, expectedCount);
    let sourceFileCount = 0;
    const pendingList = [path.join(kRepositoryRoot, 'Source')];
    while (pendingList.length > 0) {
        const directoryPath = pendingList.pop();
        for (const dirent of fs.readdirSync(directoryPath, { withFileTypes: true })) {
            if (dirent.isDirectory())
                pendingList.push(path.join(directoryPath, dirent.name));
            else if (/\.(cpp|h|inl)$/.test(dirent.name))
                sourceFileCount += 1;
        }
    }
    assert.equal(readSourceCount, sourceFileCount, 'the scanner reads every source file under Source');

    // `_RANGE` 매크로는 설명 뒤에 최솟값 · 최댓값이 더 온다. 설명 칸 하나만 읽어야 따옴표 글이 그대로 남지 않는다.
    assert.deepEqual(catalog.globalVariables.filter((variable) => variable.description.startsWith('"')).map((variable) => variable.name), []);
    const findVariable = (name) => catalog.globalVariables.find((variable) => variable.name === name);
    assert.equal(findVariable('gv_stressTestMeshes').valueType, ValueType.Integer);
    const viewMode = findVariable('gv_viewMode');
    assert.equal(viewMode.valueType, ValueType.Enum, 'the view mode is an enum variable, picked by enumerator name');
    assert.equal(viewMode.moduleName, 'Engine');
    assert.equal(viewMode.enumeratorList[0], 'Lit');
    assert.ok(viewMode.enumeratorList.includes('Wireframe'));
    // 백엔드 이름을 여기 다시 적지 않는다 — 적어 두면 백엔드를 더할 때마다 이 테스트가 진다. 백엔드 표의 줄을 스캐너와 따로 읽어 견준다.
    const backendRows = JSON.parse(fs.readFileSync(path.join(kRepositoryRoot, 'Config/Build/CookContract.json'), 'utf8')).rhi_backends;
    assert.ok(backendRows.length > 0);
    const rhiBackend = findVariable('gv_rhiBackend');
    assert.equal(rhiBackend.valueType, ValueType.Enum);
    assert.deepEqual(rhiBackend.enumeratorList, backendRows.map((row) => row.name), 'the enumerators read from C++ are the table rows in order, without the trailing Count');
    assert.equal(rhiBackend.defaultText, catalog.exclusiveGroups[0].defaultLabel, 'SW_RHI_BACKEND_DEFAULT resolves through the JSON table');
    assert.equal(findVariable('gv_rhiImmediateSubmit').valueType, ValueType.Boolean, 'a call split over several lines is read');
    assert.equal(findVariable('gv_profileFrames').tag, 'test');
    assert.equal(findVariable('gv_tracyViewerPath').valueType, ValueType.String, 'sw::GlobalString maps through the profile type_map');
    assert.equal(findVariable('gv_stressTestMeshes').variantName, '', 'the game folder is not a variant - the repository builds one game');

    const macroList = loaded.profile.globalVariable.macroList;
    assert.deepEqual(catalog.tagList.map((tagInfo) => tagInfo.tag), Array.from(new Set(macroList.map((macro) => macro.tag))), 'tags in profile macro order');
    assert.equal(catalog.tagList[0].label, macroList[0].label);
    assert.equal(catalog.tagList.reduce((sum, tagInfo) => sum + tagInfo.count, 0), catalog.globalVariables.length, 'every variable falls in exactly one tag');

    const width = catalog.argumentList.find((argument) => argument.name === 'WIDTH');
    assert.deepEqual(width.spellings, ['W']);
    assert.equal(width.group, kGeneralGroup);
    assert.deepEqual(catalog.argumentList.filter((argument) => argument.group === 'rhi').map((argument) => [argument.name, argument.label, argument.spellings]),
        backendRows.map((row) => [row.command_line_argument, row.name, [row.command_line_name]]), 'the rhi group is the table rows in order');

    // 공유 프리셋: 적힌 명령줄 글이 모두 카탈로그의 제 칸으로 읽히고(철자가 바뀌면 사용자 인자로 떨어진다) 값이 맞다.
    const importOptions = { commandLine: loaded.profile.commandLine, namePrefix: loaded.profile.globalVariable.namePrefix, cacheValueMap: {} };
    assert.ok(loaded.profile.presetList.length > 0);
    for (const preset of loaded.profile.presetList) {
        const imported = LaunchArgumentUtil.importCommandLine(preset.argumentList, preset.environments, catalog, LaunchArgumentUtil.makeEmptySelection(), importOptions);
        assert.deepEqual(imported.customArguments, [], `shared preset "${preset.name}" names only catalog entries`);
        const composed = LaunchArgumentUtil.composeCommandLine(catalog, imported, importOptions);
        assert.deepEqual(composed.issues, []);
        assert.equal(composed.argumentList.length, preset.argumentList.length);
    }

    // 값 출처(시나리오 · 씬): 가리키는 항목이 카탈로그의 글 항목이고, 후보 값이 실제 파일을 가리킨다.
    for (const valueSource of loaded.profile.valueSources) {
        for (const name of valueSource.globalVariables)
            assert.equal(findVariable(name) === undefined ? 'missing' : findVariable(name).valueType, ValueType.String, `value source variable ${name}`);
        for (const name of valueSource.argumentList)
            assert.ok(catalog.argumentList.some((argument) => argument.name === name && argument.valueType === ValueType.String), `value source argument ${name}`);
    }
    const scenarioSource = ValueSource.findValueSource(loaded.profile, EntryType.Argument, 'Scenario');
    const scenarioList = await ValueSource.collectValueCandidates(kRepositoryRoot, scenarioSource);
    assert.ok(scenarioList.length > 100, `${scenarioList.length} scenarios`);
    assert.ok(scenarioList.every((value) => /^dev\/(engine|editor|game)\/automation\/.+\.scenario\.xml$/.test(value)), 'a scenario value is its asset path');
    assert.ok(fs.existsSync(path.join(kRepositoryRoot, 'Content/editor/dev', scenarioList.find((value) => value.startsWith('dev/editor/')).slice('dev/editor/'.length))));
    assert.equal(scenarioSource.separator, ',', '-scenario takes several paths joined by a comma');
    const scenes = await ValueSource.collectValueCandidates(kRepositoryRoot, ValueSource.findValueSource(loaded.profile, EntryType.GlobalVariable, 'gv_firstScene'));
    assert.ok(scenes.includes('dev/engine/maps/world/editor_test.scene.xml'), 'a development scene carries the dev/ domain');
    assert.ok(scenes.some((value) => value.startsWith('game/maps/')), 'a content scene has no root folder in its asset path');
});

test('an enum defined after the variable was first read is resolved on the next catalog', async () => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), 'launch-args-'));
    try {
        fs.mkdirSync(path.join(root, 'src'), { recursive: true });
        fs.writeFileSync(path.join(root, 'src', 'flags.inc'), 'FLAG( USE_GL, "gl", false )\nFLAG( USE_VK, "vk", false )\n');
        fs.writeFileSync(path.join(root, 'src', 'Use.cc'), 'DEFINE_CVAR( mode, Mode, Mode::B, "m" );\n');
        const scanner = new CatalogScanner(root, makeForeignProfile());
        await scanner.scanAll();
        const before = scanner.makeCatalog();
        assert.equal(before.globalVariables[0].valueType, ValueType.String, 'no enum definition yet - edited as text');
        assert.equal(before.problems.length, 1);

        const enumPath = path.join(root, 'src', 'Mode.cc');
        fs.writeFileSync(enumPath, 'enum class Mode { A, B };\n');
        assert.equal(await scanner.rescanFile(enumPath), true);
        const after = scanner.makeCatalog();
        assert.deepEqual(after.problems, []);
        assert.deepEqual([after.globalVariables[0].valueType, after.globalVariables[0].enumeratorList, after.globalVariables[0].defaultText], [ValueType.Enum, ['A', 'B'], 'B']);
    } finally {
        fs.rmSync(root, { recursive: true, force: true });
    }
});

test('rescanFile picks up a new definition and forgets a removed one', async () => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), 'launch-args-'));
    try {
        const sourcePath = path.join(root, 'src', 'core', 'Probe.cc');
        fs.mkdirSync(path.dirname(sourcePath), { recursive: true });
        fs.writeFileSync(sourcePath, 'int x;\n');
        const scanner = new CatalogScanner(root, makeForeignProfile());
        await scanner.scanAll();
        assert.equal(scanner.makeCatalog().globalVariables.length, 0);

        fs.writeFileSync(sourcePath, 'DEFINE_CVAR( probe, bool, false, "p" );\n');
        assert.equal(await scanner.rescanFile(sourcePath), true);
        assert.deepEqual(scanner.makeCatalog().globalVariables.map((variable) => variable.name), ['probe']);

        fs.rmSync(sourcePath);
        assert.equal(await scanner.rescanFile(sourcePath), true);
        assert.equal(scanner.makeCatalog().globalVariables.length, 0);
        assert.equal(await scanner.rescanFile(path.join(root, 'README.md')), false);
    } finally {
        fs.rmSync(root, { recursive: true, force: true });
    }
});
