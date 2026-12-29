/**
 * @file Core/Memory/WeakRef.h
 * @brief 약한 참조(`WeakRef<T>`)입니다 — 가리키는 객체가 먼저 사라지면 참조가 스스로 비어, 날 포인터로 사라진 객체를 부르지 않습니다.
 * @details 수명이 다른 두 소유자 사이(엔진 UI 시스템이 소유한 화면 ↔ 게임 인스턴스 · 씬 · 컴포넌트가 소유한 모델)의 빌림에 쓴다.
 *          언리얼 `TWeakObjectPtr` · `TWeakPtr` 자리다. 가리켜지는 객체는 전역 객체 표 없이 구독 대상(`Subscription::Target<>`)을 멤버로 들고, 소멸할 때 대상이 닫히며
 *          낸 구독을 모두 무효화한다 — 참조는 그 구독이 살아 있을 때만 객체 주소를 돌려준다.
 *
 *          class ChatLog
 *          {
 *          public:
 *              Subscription::Target<>& getSubscriptionTarget() { return _subscriptionTarget; }
 *          private:
 *              ...
 *              Subscription::Target<> _subscriptionTarget; // 맨 끝 멤버 — 먼저 닫혀, 다른 멤버가 사라지는 동안 참조가 객체를 돌려주지 않는다
 *          };
 *          WeakRef<ChatLog> model{ log };                     // 객체의 `getSubscriptionTarget()` 으로 구독을 받는다
 *          if ( ChatLog* pModel = model.get() ) pModel->update();
 *
 * @note 스레드: `get` 은 객체의 소멸과 다른 스레드에서 겹치면 돌려준 주소가 곧 무효가 될 수 있다 — 객체와 같은 스레드(게임 스레드)에서 쓴다.
 */
#pragma once
#include "Core/Delegate/Subscription.h"

namespace sw
{
    /**
     * @class WeakRef
     * @brief 객체 @p T 의 약한 참조입니다. 객체가 사라지면 `get` 이 nullptr 입니다. 이동만 됩니다(구독이 이동만 된다).
     * @details @p T 는 `Subscription::Target<>& getSubscriptionTarget()` 을 내놓는다 — 객체와 구독 대상을 따로 받지 않아 다른 객체의 대상을 짝짓는 실수가 없다.
     */
    template <typename T>
    class WeakRef
    {
    public:
        /** @brief 빈 참조입니다. */
        WeakRef() = default;

        /** @brief @p object 를 가리킵니다. */
        explicit WeakRef( T& object ) noexcept
            : _pObject{ &object }
            , _lifetime{ object.getSubscriptionTarget().makeSubscription() }
        {
        }

        /** @brief 객체가 살아 있으면 그 주소, 비었거나 객체가 사라졌으면 nullptr 입니다. */
        [[nodiscard]] T* get() const noexcept { return _lifetime.isActive() ? _pObject : nullptr; }
        /** @brief 비웁니다. */
        void reset() noexcept
        {
            _lifetime.reset();
            _pObject = nullptr;
        }

    private:
        T*           _pObject{ nullptr };
        Subscription _lifetime{}; ///< 객체의 구독 대상이 낸 구독 — 객체가 사라지면 무효가 된다
    };
} // namespace sw
