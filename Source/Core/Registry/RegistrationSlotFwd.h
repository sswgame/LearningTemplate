/**
 * @file RegistrationSlotFwd.h
 * @brief `RegistrationSlot<T>` 의 앞 선언과 칸을 돌려주는 함수의 선언 매크로입니다. 헤더가 칸 접근자만 선언할 때 `RegistrationSlot.h`(목록 전체)를 끌어오지 않게 한다.
 */
#pragma once

namespace sw
{
    template <typename T>
    class RegistrationSlot;
} // namespace sw

/**
 * @brief `SW_DEFINE_REGISTRATION_SLOT` 이 정의하는 함수의 선언(세미콜론 앞까지)입니다. 선언이 따로 필요한 쪽(클래스 멤버 · 다른 TU)은 이 매크로만 쓴다.
 * @details 칸은 정적 초기화(등록자 생성자)에서 불려 던지면 잡을 곳이 없으므로 `noexcept` 가 계약이다. 정의 매크로가 같은 매크로를 지나므로 선언과 정의가 어긋날 수 없다.
 */
#define SW_DECLARE_REGISTRATION_SLOT( getName, T ) ::sw::RegistrationSlot<T>& getName() noexcept
