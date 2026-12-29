/**
 * @file StreamParseResult.h
 * @brief 바이트 스트림 증분 파서(HTTP/1.1 머리 · 메시지 · RESP · 길이 접두 프레임 · WebSocket 프레임 · PROXY 머리)가 한 번 진행한 결과입니다.
 * @details 받은 바이트를 넣고 끝날 때까지 다시 부르는 파서가 함께 쓴다. llhttp · picohttpparser 의 "더 받아야 함 / 끝 / 오류" 셋과 같은 자리다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 증분 파서 한 단계의 결과입니다. */
    ENUM()
    enum class [[nodiscard]] StreamParseResult : uint8
    {
        NeedMore = 0, ///< 아직 끝나지 않았다. 더 받아야 한다
        Complete,     ///< 값(메시지 · 프레임 · 머리) 하나를 끝까지 읽었다
        Failed,       ///< 형식이 깨졌거나 상한을 넘었다. 이후 바이트는 읽지 않는다(연결을 닫는다)
    };
} // namespace sw
