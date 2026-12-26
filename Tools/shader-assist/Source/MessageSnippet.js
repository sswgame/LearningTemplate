'use strict';

/**
 * @file MessageSnippet.js
 * @brief 셰이더 메시지 매크로(`SW_GPU_*`)의 자동 완성 조각을 헤더에서 만듭니다. 이름 · 인자 · id 를 여기 다시 적지 않아 헤더가 바뀌면 따라갑니다.
 */

const kMessageHeaderSpec = 'gpu/gpu_message.hlsli';
const kMessageIDHeaderSpec = 'shared/gpu/gpu_message_ids.hlsli';
/** @brief 매크로 인자 이름 → 그 자리에 고를 id 의 앞말입니다. */
const kMapIDPrefix = Object.freeze({ messageID: 'SW_GPU_MESSAGE_ID_', conditionID: 'SW_GPU_ASSERT_ID_' });

/**
 * @brief 조각 `[{ name, body, description }]` 입니다. `body` 는 VS Code 의 조각 문법입니다.
 * @param header `gpu_message.hlsli` 의 `parseShader` 결과입니다. @param idHeader `gpu_message_ids.hlsli` 의 것입니다. @param headerText 헤더의 글(쓰는 법 줄에서 설명을 얻는다)입니다.
 * @details 셰이더가 쓰는 매크로는 메시지를 끈 구성에서도 펼쳐져야 해 헤더가 갈래마다 정의합니다. 한 번만 정의한 것(`SW_GPU_MESSAGE_ARGS`)은 헤더 안에서만 씁니다.
 */
function makeMessageSnippets(header, idHeader, headerText) {
    const mapParameters = new Map();
    for (const { name, listParameter } of header.listSymbol) {
        if (listParameter !== null && name.startsWith('SW_GPU_') && header.listSymbol.filter((symbol) => symbol.name === name).length > 1)
            mapParameters.set(name, listParameter);
    }
    const listID = idHeader.listSymbol.map((symbol) => symbol.name);
    const makeCall = (name, bLinked) => {
        const listArgument = mapParameters.get(name).map((parameter, index) => {
            const listChoice = kMapIDPrefix[parameter] === undefined ? [] : listID.filter((id) => id.startsWith(kMapIDPrefix[parameter]));
            return bLinked || listChoice.length === 0 ? `\${${index + 1}:${parameter}}` : `\${${index + 1}|${listChoice.join(',')}|}`;
        });
        return `${name}( ${listArgument.join(', ')} )`;
    };
    return Array.from(mapParameters.keys()).filter((name) => !name.endsWith('_END') || !mapParameters.has(name.replace(/END$/, 'BEGIN'))).map((name) => {
        const endName = name.replace(/BEGIN$/, 'END');
        const bPaired = endName !== name && mapParameters.has(endName);
        const usageMatch = new RegExp(`^ \\*\\s+${name}\\(.*?//\\s*(.*)$`, 'm').exec(headerText);
        // 여는 매크로가 블록 괄호를 열어 닫는 매크로 없이는 컴파일되지 않는다. 그래서 짝을 함께 넣는다.
        return { name, body: bPaired ? `${makeCall(name, false)}\n\t$0\n${makeCall(endName, true)}` : `${makeCall(name, false)};`, description: usageMatch === null ? '' : usageMatch[1].trim() };
    });
}

module.exports = {
    kMessageHeaderSpec,
    kMessageIDHeaderSpec,
    makeMessageSnippets,
};
