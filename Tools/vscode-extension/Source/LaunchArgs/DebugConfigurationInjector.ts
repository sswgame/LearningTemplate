/**
 * @file DebugConfigurationInjector.ts
 * @brief 디버그 구성이 시작되기 직전에 끼어들어, 패널에서 고른 인자 · 환경 변수를 넣습니다(CodeLLDB 포함).
 * @details 진입점(`Extension.ts`)이 모든 디버거 종류에 건 resolve 훅이 부릅니다.
 *          - `launch.json` 구성에 `"launchArgs": "append"` 또는 `"replace"` 를 적은 구성만 인자를 받습니다.
 *          - CMake Tools 디버그가 CodeLLDB 로 갈 때(`cmake.debugConfig.type: "lldb"`) 환경 변수를 CodeLLDB 모양(`env`)으로 옮깁니다.
 *            인자는 CMake Tools 가 이미 `cmake.debugConfig.args` 에서 넣었으므로 다시 넣지 않습니다.
 *          F5 를 누른 순간의 패널 상태를 씁니다. 디스크에는 아무것도 쓰지 않습니다.
 */

import * as vscode from 'vscode';

import { isPlainObject } from '../Common/JSONFile';
import { kLaunchInjectKey, LaunchInjectMode } from './Commands';
import type { LaunchArgumentController } from './LaunchArgumentController';
import { EnvironmentVariable, splitCommandLineText } from './LaunchArgumentUtil';

/**
 * @brief 환경 변수를 `environment: [{ name, value }]` 배열로 읽는 MS C++ 디버거입니다. 그 밖(CodeLLDB `lldb` · node · python …)은 `env` 객체를 씁니다.
 * @details CMake Tools 도 배열 모양으로 넘깁니다.
 */
const kSetEnvironmentArrayDebugger = new Set(['cppdbg', 'cppvsdbg']);

/**
 * @brief 디버그 구성 하나를 디버거가 받기 직전에 고칩니다.
 * @details 둘을 합니다.
 *          1. 환경 변수 모양 맞추기 — `env` 객체를 읽는 디버거(CodeLLDB 등)인데 `environment` 배열이 있으면 `env` 로 옮깁니다.
 *             CMake Tools 디버그(`cmake.debugConfig.type: "lldb"`)가 환경 변수를 cppdbg 모양으로 넘기기 때문입니다. 이미 있는 `env` 키가 이깁니다.
 *          2. 주입 — 구성에 `"launchArgs": "append"`(기존 `args` 뒤에) · `"replace"`(기존 `args` 대신)가 있으면 패널의 인자 · 환경 변수를 넣습니다.
 *             그 칸이 없는 구성은 인자를 건드리지 않습니다(손으로 적은 구성을 몰래 바꾸지 않는다).
 * @return `{ config, bInjected, problem }` — `config` 는 새 객체이고 @p config 는 바꾸지 않습니다. `problem` 은 모르는 주입 방식 등입니다.
 */
export function applyLaunchArguments(config: vscode.DebugConfiguration, listArgument: string[], listEnvironment: EnvironmentVariable[]): { config: vscode.DebugConfiguration; bInjected: boolean; problem: string } {
    const result = { config: { ...config }, bInjected: false, problem: '' };
    const nextConfig = result.config;
    const bEnvironmentArray = kSetEnvironmentArrayDebugger.has(nextConfig.type);
    if (bEnvironmentArray === false && Array.isArray(nextConfig.environment)) {
        const environmentFromArray: Record<string, string> = {};
        for (const item of nextConfig.environment) {
            if (isPlainObject(item) && typeof item.name === 'string')
                environmentFromArray[item.name] = item.value === undefined ? '' : String(item.value);
        }
        const existingEnvironment = isPlainObject(nextConfig.env) ? nextConfig.env : {};
        nextConfig.env = { ...environmentFromArray, ...existingEnvironment };
        delete nextConfig.environment;
    }

    if ((kLaunchInjectKey in nextConfig) === false)
        return result;
    const mode = nextConfig[kLaunchInjectKey];
    delete nextConfig[kLaunchInjectKey];
    if (mode !== LaunchInjectMode.Append && mode !== LaunchInjectMode.Replace) {
        result.problem = `"${kLaunchInjectKey}": "${mode}" 는 "${LaunchInjectMode.Append}" · "${LaunchInjectMode.Replace}" 가 아니라 인자를 넣지 않았습니다`;
        return result;
    }

    let listExistingArgument: string[] = [];
    if (Array.isArray(nextConfig.args))
        listExistingArgument = nextConfig.args.map(String);
    else if (typeof nextConfig.args === 'string')
        listExistingArgument = splitCommandLineText(nextConfig.args);
    nextConfig.args = mode === LaunchInjectMode.Replace ? listArgument.slice() : listExistingArgument.concat(listArgument);

    if (bEnvironmentArray) {
        const uniqueInjectedName = new Set(listEnvironment.map((item) => item.name));
        const listExistingEnvironment = Array.isArray(nextConfig.environment) ? nextConfig.environment.filter((item: EnvironmentVariable) => uniqueInjectedName.has(item.name) === false) : [];
        nextConfig.environment = listExistingEnvironment.concat(listEnvironment.map((item) => ({ name: item.name, value: item.value })));
    } else if (listEnvironment.length > 0) {
        const existingEnvironment = isPlainObject(nextConfig.env) ? nextConfig.env : {};
        nextConfig.env = { ...existingEnvironment, ...Object.fromEntries(listEnvironment.map((item) => [item.name, item.value])) };
    }
    result.bInjected = true;
    return result;
}

/** @brief 디버그 구성을 고칩니다. 구성을 만들지는 않습니다. */
export class DebugConfigurationInjector {
    constructor(private readonly _controller: LaunchArgumentController, private readonly _logger: vscode.LogOutputChannel) {}

    /**
     * @brief VS Code 가 디버그를 시작하기 직전(변수 치환 전)에 부릅니다.
     * @return 고친 구성입니다. 고칠 것이 없으면 같은 내용의 사본입니다.
     */
    async resolveDebugConfiguration(config: vscode.DebugConfiguration): Promise<vscode.DebugConfiguration> {
        const launchPayload = kLaunchInjectKey in config ? await this._controller.makeLaunchPayload() : { listArgument: [], listEnvironment: [] };
        const result = applyLaunchArguments(config, launchPayload.listArgument, launchPayload.listEnvironment);
        if (result.problem !== '') {
            this._logger.warn(`${config.name}: ${result.problem}`);
            void vscode.window.showWarningMessage(`Launch Args: ${config.name} — ${result.problem}`);
        }
        if (result.bInjected)
            this._logger.info(`${config.name} (${config.type}): injected ${JSON.stringify(result.config.args)}`);
        return result.config;
    }
}
