/**
 * @file MessageSnippet.ts
 * @brief 셰이더 메시지 매크로(`SW_GPU_*`)의 자동 완성 조각을 헤더에서 만듭니다. 이름 · 인자를 여기 다시 적지 않아 헤더가 바뀌면 따라갑니다.
 */

import type { ShaderFile } from './ShaderText';

export const kMessageHeaderSpec = 'gpu/gpu_message.hlsli';

/** @brief 자동 완성 조각입니다. `body` 는 VS Code 의 조각 문법입니다. */
export interface MessageSnippet { name: string; body: string; description: string }

/**
 * @brief 헤더(`gpu_message.hlsli`)의 매크로를 조각으로 만듭니다.
 * @details 셰이더가 쓰는 매크로는 헤더의 "쓰는 법" 에 줄 머리로 적힌 것입니다. 그 줄의 `//` 뒤가 설명입니다. 적지 않은 것(`SW_GPU_MESSAGE_ARGS`)은 다른 매크로의 인자나 헤더 안에서만 씁니다.
 */
export function makeMessageSnippets(header: ShaderFile, headerText: string): MessageSnippet[] {
    const mapUsage = new Map(Array.from(headerText.matchAll(/^ \*\s+(SW_GPU_\w+)\(.*?\/\/\s*(.*)$/gm), ([, name, description]) => [name, description.trim()]));
    const mapParameters = new Map(header.listSymbol.flatMap(({ name, listParameter }) => (listParameter !== null && mapUsage.has(name) ? [[name, listParameter]] : [])));
    const makeCall = (name: string): string => `${name}( ${mapParameters.get(name)!.map((parameter, index) => `\${${index + 1}:${parameter}}`).join(', ')} )`;
    return Array.from(mapParameters.keys()).filter((name) => !name.endsWith('_END') || !mapParameters.has(name.replace(/END$/, 'BEGIN'))).map((name) => {
        const endName = name.replace(/BEGIN$/, 'END');
        const bPaired = endName !== name && mapParameters.has(endName);
        // 여는 매크로가 블록 괄호를 열어 닫는 매크로 없이는 컴파일되지 않는다. 그래서 짝을 함께 넣는다.
        return { name, body: bPaired ? `${makeCall(name)}\n\t$0\n${makeCall(endName)}` : `${makeCall(name)};`, description: mapUsage.get(name)! };
    });
}
