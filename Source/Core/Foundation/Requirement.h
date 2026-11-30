/**
 * @file Requirement.h
 * @brief 무엇이 꼭 있어야 하는지(서브시스템 칸 · RHI 장치 기능 · XML 속성 · JSON 멤버)를 적는 값입니다. 없을 때 무엇을 하는지는 쓰는 쪽이 정한다.
 * @details 직렬화 읽기도 따로 열거를 두지 않고 이것을 쓴다. 한 뜻의 열거가 둘이면 층 사이에 변환이 생긴다.
 *          읽기에서 `Optional` 은 넣어 둔 값(정의의 초기값)을 두고 성공이고, `Required` 는 `Xml.MissingRequired` · `JSON.MissingRequired` 오류다.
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
