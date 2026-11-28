/**
 * @file PassKey.h
 * @brief 모든 패스키(passkey, 친구만 만드는 빈 열쇠 형식)의 바탕입니다.
 * @details 열쇠는 물려받기만 하면 복사 · 이동 · 대입이 막힌다. 받은 쪽은 `const Key&` 로만 받고 멤버 · 람다 캡처에 들고 나가지 못하며, 만드는 쪽은 임시(`Key{}`)로만 넘긴다.
 *          새 열쇠가 복사를 다시 열지 못하게 하려고 규칙을 이 형식 하나에 둔다. 빈 바탕이라 크기 · 실행 비용은 없다.
 *          언리얼 · 유니티 · Godot 에는 이 관용구의 공용 바탕이 없다(Chromium `base::PassKey` 는 복사를 연다).
 * @note 파생 열쇠는 생성자를 private 로, 본문과 함께 `Key() {}` 로 적는다. `= default` 면 C++17 집합체가 될 수 있어 `{}` 가 private 를 비켜 간다.
 */
#pragma once

namespace sw
{
    /** @class PassKey @brief 파일 머리말 참고. 파생 열쇠만 만든다. */
    class PassKey
    {
    public:
        PassKey( const PassKey& )            = delete;
        PassKey& operator=( const PassKey& ) = delete;

    protected:
        constexpr PassKey() noexcept = default;
        ~PassKey()                   = default;
    };
} // namespace sw
