/**
 * @file PassKey.h
 * @brief 잘못된 호출 · 전달을 형식으로 막는 바닥 형식 묶음입니다. 패스키 바탕(`PassKey` · `KeyIssuer`)과 쓰임마다 다른 번호 형식(`TypedID`)을 둔다.
 * @details 패스키(passkey, 친구만 만드는 빈 열쇠 형식)는 물려받기만 하면 복사 · 이동 · 대입이 막힌다. 받은 쪽은 `const Key&` 로만 받고 멤버 · 람다 캡처에 들고 나가지 못하며,
 *          만드는 쪽은 임시(`Key{}`)로만 넘긴다. 새 열쇠가 복사를 다시 열지 못하게 하려고 규칙을 이 형식 하나에 둔다. 빈 바탕이라 크기 · 실행 비용은 없다.
 *          언리얼 · 유니티 · Godot 에는 이 관용구의 공용 바탕이 없다(Chromium `base::PassKey` 는 복사를 연다).
 * @note 주인 하나만 만드는 열쇠는 `OwnerKey<TOwner>`. 그 밖의 파생 열쇠는 생성자를 private 로, 본문과 함께 `Key() {}` 로 적는다. `= default` 면 C++17 집합체가 될 수 있어 `{}` 가 private 를 비켜 간다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include <type_traits>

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

    /**
     * @class KeyIssuer
     * @brief 위 층이 아래 층 열쇠 @p TKey 를 내는 바탕입니다. 열쇠는 `friend class KeyIssuer<자기>;` 한 줄로 받고, 위 층의 접근 형식이 이것을 private 로 물려받아
     *        자기 친구 목록에만 열쇠를 낸다(`EngineThreadAccess` 꼴). 그래서 아래 층 헤더는 위 층 형식 이름을 적지 않는다.
     * @details 물려받는 줄이 허가를 적는 자리다. 테스트는 테스트 파일 안에서 물려받는다. 언리얼 · 유니티 · Godot 은 층 사이 접근을 모듈 공개 API 로만 가르고 이 자리가 없다.
     */
    template <typename TKey>
    class KeyIssuer
    {
    protected:
        [[nodiscard]] static TKey issueKey() { return TKey{}; }
    };

    /**
     * @class TypedID
     * @brief 쓰임(@p TTag)마다 다른 정수 번호 값 형식입니다. 크기 · 복사 비용은 @p TValue 와 같다.
     * @details 번호가 모두 정수 별칭이면 재생 id 를 에미터 자리에, 글리프 번호를 면 자리에 넘겨도 컴파일된다(RHI 핸들 · bindless 번호에서 되풀이된 결함, `RHIHandle` 이 같은 일을 막는다).
     *          번호끼리 · 정수와 번호 사이에 암묵 변환이 없다. 정수에서 만들 때는 명시로만, 값을 꺼낼 때는 `getValue` 로만 한다(로그 · 표의 자리 · 백엔드 경계).
     *          기본 생성은 없음(@p kNoneValue)이다.
     *          언리얼 `TStrongTypedef` · Godot `RID` 와 같은 자리다.
     */
    template <typename TTag, typename TValue, TValue kNoneValue = TValue{ 0 }>
    class TypedID
    {
        static_assert( std::is_integral_v<TValue>, "TypedID wraps an integer" );

    public:
        using ValueType = TValue;

        constexpr TypedID() noexcept = default;
        /** @brief 정수에서 만듭니다. 명시로만 부른다. 번호를 내는 쪽 · 테스트가 쓴다. */
        template <typename TInt, std::enable_if_t<std::is_integral_v<TInt> && std::is_same_v<TInt, bool> == false, int> = 0>
        constexpr explicit TypedID( TInt value ) noexcept
            : _value( static_cast<TValue>( value ) )
        {
        }

        [[nodiscard]] constexpr TValue getValue() const noexcept { return _value; }
        [[nodiscard]] constexpr bool   isValid() const noexcept { return _value != kNoneValue; }
        /** @brief 해시 컨테이너 키로 쓸 때의 해시입니다(`DefaultHash` 가 부른다). */
        [[nodiscard]] constexpr uint64 computeHash() const noexcept { return static_cast<uint64>( _value ); }

        friend constexpr bool operator==( TypedID lhs, TypedID rhs ) noexcept { return lhs._value == rhs._value; }
        friend constexpr bool operator!=( TypedID lhs, TypedID rhs ) noexcept { return lhs._value != rhs._value; }
        friend constexpr bool operator<( TypedID lhs, TypedID rhs ) noexcept { return lhs._value < rhs._value; }

    private:
        TValue _value{ kNoneValue };
    };

    /**
     * @class OwnerKey
     * @brief 주인 형식 @p TOwner 하나만 만들 수 있는 열쇠입니다. 생성자를 `create` 만 부르게 하는 `CreateKey` 꼴(`make_shared` 가 부르려면 생성자가 공개여야 한다)과 "이 클래스만 만든다" 는 증표가 쓴다.
     * @details 열쇠는 `using CreateKey = OwnerKey<Mesh>;` 한 줄로 둔다. 주인 하나에 열쇠 둘이 필요하면(같은 형식이 된다) 이 형식이 아니라 `PassKey` 를 직접 물려받는다.
     *          생성자를 사용자 제공으로 둔 까닭(`= default` 면 C++17 집합체라 `{}` 가 private 를 비켜 간다)과 NOLINT 는 이 한 곳에만 적는다.
     */
    template <typename TOwner>
    class OwnerKey final : public PassKey
    {
        friend TOwner;

    private:
        OwnerKey() {} // NOLINT(modernize-use-equals-default): 사용자 제공 생성자라야 C++17 집합체가 아니다 — 집합체면 아무나 `{}` 로 만든다
    };

    /**
     * @class WorkerReadFence
     * @brief "지금 이 주인의 데이터를 읽는 워커가 없다" 는 증표입니다. 워커 읽기와 겹쳐 고치는 길을 형식으로 막는다.
     * @details 워커가 읽는 데이터(내비메시 타일 · 격자 · 물리 씬)를 바꾸는 함수가 이 증표를 인자로 받으면, 워커를 기다리지(수확 · 읽기 구간 닫기) 않고 바꾸는 코드는
     *          컴파일되지 않는다. 증표는 주인 형식(`TOwner`)만 만든다. 주인마다 다른 형식이라 격자 줄의 증표로 내비메시를 바꾸지 못한다.
     *          경로 줄(`PathRequestQueue::Fence` — `complete` · `clear`)과 물리 읽기 구간(`ScenePhysicsSubsystem::closeReadScope`)이 같은 형식을 쓴다.
     *          유니티 잡 시스템의 안전 핸들(`AtomicSafetyHandle`)이 읽기 · 쓰기 겹침을 한 장치로 잡는 자리를 컴파일 시간 형식으로 둔다.
     *          증표는 받은 그 순간에만 참이다. 그래서 복사를 바탕(`PassKey`)이 막아 멤버에 두었다가 워커가 다시 돈 뒤에 쓰지 못하게 한다. 함수는 `const WorkerReadFence&` 로 받는다.
     */
    template <typename TOwner>
    class WorkerReadFence : public PassKey
    {
        friend TOwner;

    private:
        WorkerReadFence() {} // NOLINT(modernize-use-equals-default): 사용자 제공 생성자라야 C++17 집합체가 아니다 — 집합체면 아무나 `{}` 로 만든다
    };
} // namespace sw
