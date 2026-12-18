/**
 * @file HotReloadKind.h
 * @brief 리로드 결과를 적은 길(설정 · 에셋 · 셰이더 · 모듈)입니다. 이름은 리플렉션(`ENUM`)이 낸다(`getEnumName`).
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @enum HotReloadKind @brief 결과를 적은 리로드 길입니다. 이름(표 · 감시 값 `Reload.Count.<길>`)은 열거자 이름이다. */
    ENUM()
    enum class HotReloadKind : uint8
    {
        Config, ///< `ConfigHotReloadSubsystem`(호스트 설정 · 등록된 설정 처리기)
        Asset,  ///< 에디터 `AssetHotReloadSubsystem`(에셋 캐시 · 원본 임포트)
        Shader, ///< `ShaderRecompiler`(셰이더 재컴파일)
        Module, ///< `ModuleHotReloadManager`(모듈 빌드 · 교체)
        Count,  ///< 끝 표식(길의 수)이라 길이 아니다
    };
} // namespace sw
