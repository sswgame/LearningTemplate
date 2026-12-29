/**
 * @file RigNamedWeight.h
 * @brief 이름 붙은 가중치 하나(`RigNamedWeight`)입니다. 리그의 모프 · 슬롯 출력과 체형 · 피팅의 모프 입력이 같은 값을 주고받습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

namespace sw
{
    /** @brief 이름 붙은 가중치 하나입니다(포즈 구동이 낸 모프 가중치 · 시퀀서 슬롯 가중치 · 체형이 정한 모프 가중치). */
    struct RigNamedWeight
    {
        hashed_string _name{};
        float32       _weight{ 0.0f };
    };
} // namespace sw
