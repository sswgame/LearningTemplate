'use strict';

/**
 * @file ServerConfig.js
 * @brief 쿠커의 컴파일 계획에서 HLSL 언어 서버(shader-validator)의 설정 둘을 만듭니다 — 모든 파일에 드는 덮어쓰기 설정과, 진입점마다의 변형 목록. VS Code 를 모릅니다.
 * @details 서버는 DXC 로만 보므로 계획의 첫 DXC 형식을 씁니다(`shader-syntax-check --headers` 와 같은 고르기). 변형은 진입점마다 define 하나하나가 한 번은 들게 고릅니다
 *          (`tool_checks.py` 의 `cover_variants`). 디스크에 없는 소스(머티리얼 그래프가 만드는 셰이더)는 뺍니다.
 *          덮어쓰기 설정의 꼴(`ServerConfigOverride`)과 스테이지 이름: https://github.com/antaalt/shader-sense/blob/v2.1.1/shader-language-server/README.md
 *          변형 목록의 꼴(`deserializeShaderVariantNode`): https://github.com/antaalt/shader-validator/blob/v2.1.1/src/view/variant/variant.ts
 */

const fs = require('fs');
const path = require('path');

const kServerTool = 'dxc';
const kVariantFileName = 'variants.json';
/** @brief HLSL 프로파일의 앞머리 → 서버가 아는 스테이지 이름(shader-sense `ShaderStage`)입니다. */
const kMapProfileStage = Object.freeze({ vs: 'vertex', ps: 'fragment', cs: 'compute', gs: 'geometry', hs: 'tesselationControl', ds: 'tesselationEvaluation' });

/** @brief `이름=값` 들을 서버의 define 표로 바꿉니다. 값이 없으면 컴파일러처럼 1 입니다. */
function toDefineMap(defineList) {
    return Object.fromEntries(defineList.map((define) => {
        const separator = define.indexOf('=');
        return separator < 0 ? [define, '1'] : [define.slice(0, separator), define.slice(separator + 1)];
    }));
}

/** @brief 계획의 형식 인자 한 줄(`dxc -T ps_6_6 -D A=1 …`)에서 서버가 받는 것만 냅니다. 프로파일을 읽지 못하면 던집니다. */
function readArgumentsInternal(argumentList) {
    const profile = /^([a-z]{2})_(\d+)_(\d+)$/.exec(argumentList[argumentList.indexOf('-T') + 1] || '');
    if (argumentList.indexOf('-T') < 0 || profile === null || kMapProfileStage[profile[1]] === undefined)
        throw new Error(`컴파일 계획의 인자에서 프로파일(-T)을 읽지 못했다: ${argumentList.join(' ')}`);
    return {
        stage: kMapProfileStage[profile[1]],
        shaderModel: `ShaderModel${profile[2]}${profile[3] === '0' ? '' : `_${profile[3]}`}`,
        bSpirv: argumentList.includes('-spirv'),
        defineList: argumentList.filter((_, index) => argumentList[index - 1] === '-D'),
    };
}

/** @brief 셰이더의 저장소 경로들에서 에셋 id(소문자) → 절대 경로 표를 만듭니다. @param layout `ContentLayout` 입니다. */
function makeSourceMap(root, shaderPaths, layout) {
    const sourcePathMap = new Map();
    for (const filePath of shaderPaths) {
        const asset = layout.findAsset(filePath);
        if (asset !== null)
            sourcePathMap.set(`${asset.domain}/${asset.relative}`.toLowerCase(), path.join(root, filePath));
    }
    return sourcePathMap;
}

/**
 * @brief 계획(C++ `ShaderBatchCooker::writeCompilePlan` 이 쓴 JSON)에서 서버 설정을 만듭니다. DXC 형식이 없으면 던집니다.
 * @param contentRoot 연 작업 폴더의 콘텐츠 폴더(절대 경로)입니다. 계획의 `contentRoot` 는 본 작업 폴더의 것이라 쓰지 않습니다.
 * @param sourcePathMap `makeSourceMap` 의 결과입니다.
 * @return `{ format, override, variantFiles, missingList }` — `override` 는 `shader-validator.configOverride` 가 가리킬 파일의 내용, `variantFiles` 은 변형 목록 파일의 내용,
 *         `missingList` 은 디스크에 없어 뺀 소스의 id 입니다.
 */
function makeServerConfig(plan, contentRoot, sourcePathMap) {
    const format = Object.keys(plan.formats).find((name) => plan.formats[name][plan.pixelStage][0] === kServerTool);
    if (format === undefined)
        throw new Error(`컴파일 계획에 ${kServerTool} 형식이 없다(있는 것: ${Object.keys(plan.formats).join(', ')})`);
    const stageMap = new Map(Object.entries(plan.formats[format]).map(([stage, [, ...argumentList]]) => [stage, readArgumentsInternal(argumentList)]));
    const stageList = Array.from(stageMap.values());
    // 스테이지를 모르는 파일(변형을 고르지 않은 헤더)에도 들게, 모든 스테이지가 받는 define 은 전역에 둔다.
    const isShared = (define) => stageList.every(({ defineList }) => defineList.includes(define));
    const pixel = stageMap.get(plan.pixelStage);

    const fileMap = new Map();
    const coveredMap = new Map();
    const missingSet = new Set();
    for (const request of plan.requests) {
        const source = request.source.toLowerCase();
        if (!request.formats.includes(format) || !stageMap.has(request.stage))
            continue;
        const sourcePath = sourcePathMap.get(source);
        if (sourcePath === undefined) {
            missingSet.add(source);
            continue;
        }
        const entry = request.entry || plan.stages[request.stage].entry;
        const key = JSON.stringify([source, entry, request.stage]);
        const covered = coveredMap.get(key);
        if (covered !== undefined && request.defines.every((define) => covered.has(define)))
            continue;
        coveredMap.set(key, new Set([...(covered || []), ...request.defines]));
        if (!fileMap.has(sourcePath))
            fileMap.set(sourcePath, { uri: sourcePath, variants: [] });
        fileMap.get(sourcePath).variants.push({ name: entry, stage: stageMap.get(request.stage).stage, defines: toDefineMap(request.defines), includes: [path.dirname(sourcePath)] });
    }

    return {
        format,
        override: {
            includes: plan.includeRoots.map((folder) => path.join(contentRoot, folder)),
            defines: toDefineMap([...plan.engineDefines, ...plan.formatDefines[format], ...pixel.defineList.filter(isShared)]),
            stageDefine: Object.fromEntries(Array.from(stageMap, ([stage, { stage: serverStage, defineList }]) =>
                [serverStage, toDefineMap([`${plan.stages[stage].macro}=1`, ...defineList.filter((define) => !isShared(define))])])),
            hlsl: { shaderModel: pixel.shaderModel, spirv: pixel.bSpirv },
        },
        variantFiles: Array.from(fileMap.values()),
        missingList: Array.from(missingSet),
    };
}

/** @brief `makeServerConfig` 의 결과를 @p overridePath 와 그 옆의 변형 목록 파일에 쓰고, 변형 목록의 경로를 돌려줍니다. */
async function writeServerConfig(overridePath, { override, variantFiles }) {
    const variantPath = path.join(path.dirname(overridePath), kVariantFileName);
    await fs.promises.mkdir(path.dirname(overridePath), { recursive: true });
    await Promise.all([fs.promises.writeFile(overridePath, JSON.stringify(override, null, 4)), fs.promises.writeFile(variantPath, JSON.stringify(variantFiles))]);
    return variantPath;
}

module.exports = {
    makeServerConfig,
    makeSourceMap,
    writeServerConfig,
};
