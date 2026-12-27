/**
 * @file EventBase.h
 * @brief 엔진 이벤트 타입 ID 입니다(게임플레이 이벤트는 GameFramework 의 해시 ID 를 씁니다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Hash/Hash.h"
#include "Core/String/StringUtil.h"

#include <type_traits>

namespace sw
{
    // `SW_REGISTER_EVENT_ID` 가 `friend class sw::EventDispatcherSubsystem` 를 적는다. 한정된 이름의 friend 선언은 첫 선언이 될 수
    // 없으므로 여기서 미리 선언해 둔다.
    class EventDispatcherSubsystem;

    // ------------------------------------------------------------------------------
    // 1) EventTypeID — 엔진 예약은 1..255, 게임플레이는 형식 키(256 이상)
    // ------------------------------------------------------------------------------
    /**
     * @brief EventDispatcherSubsystem 의 키로 쓰는 이벤트 타입 식별자입니다. 프로세스 안에서만 쓴다(저장 · 전송하지 않는다).
     * @details 게임플레이 이벤트는 형식 키(`Hash::computeTypeKey`, 네임스페이스까지 든 형식 이름의 64 비트 해시)다. 타입 이름 글의 32 비트 해시였을 때는
     *          네임스페이스만 다른 같은 이름이 같은 ID 가 되어, 디스패처가 한 형식의 구독자에게 다른 형식의 이벤트를 넘겼다(`static_cast` 가 다른 형식으로 읽는다).
     */
    using EventTypeID = uint64;

    // 엔진 예약 구간(1..255, 0 은 무효)에는 지금 이벤트가 없다. 창 이벤트 셋은 발행하는 곳이 없어 지웠다 — 창의 최소화 · 포커스는
    // `GenericWindow` 가 들고, 크기는 `GenericWindow::registerResizeCallback` 이 알린다. 고정 ID 가 필요해지면 번호가 겹치지 않게 이 자리에 상수를 두고
    // `SW_REGISTER_EVENT_ID` 로 등록한다.

/**
 * @brief 고정된 EventTypeID 로 EventBase 를 등록합니다.
 * @warning 이 매크로 뒤는 `private:` 입니다. 멤버를 더하려면 매크로 위에 적으십시오. 아래에 적으면 조용히
 *          private 이 됩니다(`struct` 라서 기본이 public 인 것과 어긋납니다).
 * @details 이름을 모두 `sw::` 로 한정합니다 — `namespace sw` 밖에서도 쓸 수 있게. 한정하지 않으면 `EventTypeID` 를 찾지 못하고,
 *          `friend class EventDispatcherSubsystem` 는 전역에 새 클래스를 선언해 버려 진짜 디스패처가 `kType` 에 닿지 못합니다.
 */
#define SW_REGISTER_EVENT_ID( eventTypeID )                   \
    sw::EventTypeID getEventType() const override             \
    {                                                         \
        return kType;                                         \
    }                                                         \
                                                              \
private:                                                      \
    static constexpr sw::EventTypeID kType = ( eventTypeID ); \
    friend class sw::EventDispatcherSubsystem

/**
 * @brief 형식 키(`EventBase::makeGameplayTypeID`)로 게임플레이 이벤트를 등록합니다. @p TypeName 은 이 매크로를 적은 형식 자신이어야 한다(컴파일이 본다).
 * @warning `SW_REGISTER_EVENT_ID` 처럼 이 매크로 뒤는 `private:` 입니다.
 */
#define SW_DECLARE_GAMEPLAY_EVENT( TypeName )                                                                                                              \
    sw::EventTypeID getEventType() const override                                                                                                          \
    {                                                                                                                                                      \
        static_assert( std::is_same_v<std::decay_t<decltype( *this )>, TypeName>, "SW_DECLARE_GAMEPLAY_EVENT must name the event type it is written in" ); \
        return kType;                                                                                                                                      \
    }                                                                                                                                                      \
                                                                                                                                                           \
private:                                                                                                                                                   \
    static constexpr sw::EventTypeID kType = sw::EventBase::makeGameplayTypeID<TypeName>();                                                                \
    friend class sw::EventDispatcherSubsystem

    // ------------------------------------------------------------------------------
    // 2) EventBase — 큐 노드. 파생 타입은 SW_REGISTER_* 로 kType 을 심는다
    // ------------------------------------------------------------------------------
    /** @brief 디스패처 큐에 올라가는 이벤트 베이스입니다. */
    struct SW_API EventBase
    {
        /** @brief 게임플레이 이벤트 ID 의 첫 값입니다. 그 아래는 엔진 예약 구간이다. */
        static constexpr EventTypeID kFirstGameplayTypeID = 256;

        EventBase* _pNext; ///< 디스패처 큐에서 다음 이벤트(넣은 차례). 큐 잠금 안이나 꺼낸 뒤 버스 스레드만 만지므로 원자값이 아니다

        /**
         * @brief 게임플레이 이벤트 형식 @p TEvent 의 ID 입니다(`SW_DECLARE_GAMEPLAY_EVENT`). 형식 키라 형식마다 다르고, 엔진 예약 구간과 겹치지 않게 민다.
         * @details 형식 키는 형식 이름 글만 읽어 @p TEvent 가 아직 덜 정의된 자리(그 형식의 몸 안)에서도 상수식이다.
         */
        template <typename TEvent>
        static constexpr EventTypeID makeGameplayTypeID() noexcept
        {
            const EventTypeID key = Hash::computeTypeKey<TEvent>();
            return key < kFirstGameplayTypeID ? key + kFirstGameplayTypeID : key;
        }
        /** @brief 다음 포인터만 비운 상태로 만듭니다. */
        EventBase();
        /** @brief 큐 링크는 복사하지 않습니다 — 사본은 어느 큐에도 매달리지 않은 상태로 시작합니다. */
        EventBase( const EventBase& )
            : _pNext{ nullptr }
        {
        }
        /** @brief 큐 링크는 복사하지 않고 자기 링크를 유지합니다. */
        // NOLINTNEXTLINE(bugprone-unhandled-self-assignment): 링크를 복사하지 않아 본문이 비었다 — 자기 대입에도 할 일이 없다
        EventBase& operator=( const EventBase& ) { return *this; }
        /**
         * @brief 큐 링크는 가져오지 않습니다.
         * @note `noexcept` 가 계약의 일부입니다. 이동이 noexcept 가 아니면 `vector` 같은 컨테이너는 재할당 때 강한 예외
         *       보장을 지키려고 이동 대신 복사를 씁니다. 본문이 비어 있어 예외를 던질 수 없어도 표시가 있어야 합니다.
         */
        EventBase( EventBase&& ) noexcept
            : _pNext{ nullptr }
        {
        }
        /** @brief 큐 링크는 가져오지 않고 자기 링크를 유지합니다. */
        EventBase& operator=( EventBase&& ) noexcept { return *this; }
        /** @brief 가상 소멸자라 파생 이벤트를 안전하게 지울 수 있습니다. */
        virtual ~EventBase();
        /** @brief 등록된 이벤트 타입 ID 입니다. */
        virtual EventTypeID getEventType() const = 0;
    };
} // namespace sw
