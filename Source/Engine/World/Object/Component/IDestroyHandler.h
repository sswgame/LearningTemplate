/**
 * @file IDestroyHandler.h
 * @brief 게임플레이의 파괴(`GameObjectManager::destroyGameObject`)를 컴포넌트가 대신 맡는 리플렉션 인터페이스입니다.
 */
#pragma once
#include "Core/Base/Macros.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class IDestroyHandler
     * @brief 파괴를 되돌릴 수 있게 오브젝트를 남겨 두는 계약입니다(되감기의 파괴 취소).
     * @details `GameObjectManager::destroyGameObject`(과 `GameObject::destroy`)가 대상 하나에 묻습니다. 함께 지워지는 자식에는 묻지 않습니다. 씬 비우기 · 스트리밍 · 에디터는
     *          `removeGameObject`(열쇠 `ObjectRemovalKey`)로 묻지 않고 없앱니다.
     */
    REFLECT( Interface, Category = "Gameplay", DisplayName = "Destroy Handler", Tooltip = "Keeps a destroyed object around so the destruction can be undone" )
    struct SW_API IDestroyHandler
    {
        REFLECT_BODY();

        static constexpr bool kTickReadSafe = true; ///< 구현은 병렬 틱에서 불려도 된다(원자 깃발만 쓴다)

        virtual ~IDestroyHandler() = default;

        /** @brief 파괴를 맡았으면 true 입니다. false 면 평소대로 지웁니다. */
        [[nodiscard]] virtual bool handleDestroy() const = 0;
        /** @brief 맡은 파괴를 아직 확정하지 않았으면 true 입니다(`GameObject::isDestroyed`). */
        [[nodiscard]] virtual bool isDestroyHeld() const = 0;
    };

    /** @brief 주인 @p TOwner 의 `handleDestroy` 로 넘기는 포트입니다. 주인은 `PROPERTY( Interface = IDestroyHandler )` 멤버 하나로 내보냅니다. */
    template <typename TOwner>
    struct DestroyHandlerPort final : IDestroyHandler
    {
        explicit DestroyHandlerPort( TOwner& owner ) noexcept
            : _owner{ owner }
        {
        }

        [[nodiscard]] bool handleDestroy() const override { return _owner->handleDestroy(); }
        [[nodiscard]] bool isDestroyHeld() const override { return _owner->isDestroyHeld(); }

    private:
        InterfacePortOwner<TOwner> _owner;
    };
} // namespace sw
