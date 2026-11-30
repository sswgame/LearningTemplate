/**
 * @file LoopMode.h
 * @brief 재생이 끝에 닿았을 때의 반복 방식(`LoopMode`)과 재생 방향(`PlayDirection`)입니다. 재생하는 계통(시퀀서 · UI 애니메이션 · 시나리오 단계 등)이 같은 값을 쓴다.
 * @details 리플렉션 열거라 Engine/Foundation 에 둔다(Core 에는 ENUM() 이 없다). 값 집합은 Godot `Animation.LoopMode` · 유니티 `WrapMode` 를 따르고,
 *          방향은 언리얼 `UUMGSequencePlayer` 의 Forward · Reverse 와 `ULevelSequencePlayer::PlayReverse` 자리다. 속도는 크기만 들고 방향은 이 값이 정한다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 재생이 끝에 닿았을 때 무엇을 할지입니다. 파일에는 열거자 이름으로 적힌다(`"Loop"`). */
    ENUM()
    enum class LoopMode : uint8
    {
        Once     = 0, /**< 끝에서 멈추고 재생을 끝냅니다. */
        Loop     = 1, /**< 끝을 지나면 반대쪽 끝에서 같은 방향으로 이어 갑니다. */
        PingPong = 2, /**< 끝에서 방향을 뒤집어 돌아옵니다(속도 값은 그대로, 방향 표지만 뒤집는다). */
    };

    /** @brief 재생 방향입니다. 파일에는 열거자 이름으로 적힌다(`"Reverse"`). */
    ENUM()
    enum class PlayDirection : uint8
    {
        Forward = 0, /**< 처음에서 끝으로 갑니다. */
        Reverse = 1, /**< 끝에서 처음으로 갑니다. */
    };
} // namespace sw
