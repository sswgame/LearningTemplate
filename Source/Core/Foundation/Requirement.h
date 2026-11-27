/**
 * @file Requirement.h
 * @brief 무엇이 꼭 있어야 하는지(서브시스템 칸 · RHI 장치 기능)를 적는 값입니다. 없을 때 무엇을 하는지는 쓰는 쪽이 정한다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

namespace sw
{
    /** @brief 필수 여부입니다. */
    enum class Requirement : uint8
    {
        Required, ///< 없으면 실패다(서브시스템 바인딩 검사 · 장치를 만들지 않는다)
        Optional, ///< 없어도 된다(서브시스템은 `findSubsystem` 만, 장치 기능은 요구하는 자원 생성이 거절한다)
    };
} // namespace sw
