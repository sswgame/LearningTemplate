'use strict';

/**
 * @file MessageSnippet.js
 * @brief 셰이더 메시지 매크로(`SW_GPU_*`)의 자동 완성 조각을 헤더에서 만듭니다. 이름 · 인자를 여기 다시 적지 않아 헤더가 바뀌면 따라갑니다.
 */

const kMessageHeaderSpec = 'gpu/gpu_message.hlsli';

/**
 * @brief 조각 `[{ name, body, description }]` 입니다. `body` 는 VS Code 의 조각 문법입니다.
 * @param header `gpu_message.hlsli` 의 `parseShader` 결과입니다. @param headerText 헤더의 글입니다.
 * @details 셰이더가 쓰는 매크로는 헤더의 "쓰는 법" 에 줄 머리로 적힌 것입니다. 그 줄의 `//` 뒤가 설명입니다. 적지 않은 것(`SW_GPU_MESSAGE_ARGS`)은 다른 매크로의 인자나 헤더 안에서만 씁니다.
 */
function makeMessageSnippets(header, headerText) {
    const usageMap = new Map(Array.from(headerText.matchAll(/^ \*\s+(SW_GPU_\w+)\(.*?\/\/\s*(.*)$/gm), ([, name, description]) => [name, description.trim()]));
    const parameterMap = new Map(header.symbols.filter(({ name, parameterList }) => parameterList !== null && usageMap.has(name)).map(({ name, parameterList }) => [name, parameterList]));
    const makeCall = (name) => `${name}( ${parameterMap.get(name).map((parameter, index) => `\${${index + 1}:${parameter}}`).join(', ')} )`;
    return Array.from(parameterMap.keys()).filter((name) => !name.endsWith('_END') || !parameterMap.has(name.replace(/END$/, 'BEGIN'))).map((name) => {
        const endName = name.replace(/BEGIN$/, 'END');
        const bPaired = endName !== name && parameterMap.has(endName);
        // 여는 매크로가 블록 괄호를 열어 닫는 매크로 없이는 컴파일되지 않는다. 그래서 짝을 함께 넣는다.
        return { name, body: bPaired ? `${makeCall(name)}\n\t$0\n${makeCall(endName)}` : `${makeCall(name)};`, description: usageMap.get(name) };
    });
}

module.exports = {
    kMessageHeaderSpec,
    makeMessageSnippets,
};
