/**
 * @file IDestroyHandler.h
 * @brief 게임플레이의 파괴(`GameObjectManager::destroyGameObject`)를 컴포넌트가 대신 맡는 리플렉션 인터페이스입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Delegate.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class ObjectRemovalKey;

    /** @brief `DestroyUndo` 의 답입니다. */
    ENUM()
    enum class DestroyUndoResult : uint8
    {
        Undone = 0, ///< 넘긴 것을 도로 거뒀다(받는 쪽이 제 되감기로 이미 되돌렸어도 같다) — 되살린다
        Refused,    ///< 거둘 수 없다(이미 썼다 · 꺼냈다) — 되살리지 않고 파괴를 확정한다
        NotYet,     ///< 받는 쪽이 기록을 가졌는데 아직 넘겨받기 전으로 돌아가지 않았다 — 꺼 둔 채 두고 다음 되감기 걸음에 다시 묻는다
    };

    /**
     * @brief 내용을 다른 곳에 넘기고 지운 오브젝트를 되살리기 직전에 부릅니다. 넘긴 것을 도로 거두고 답합니다(`DestroyUndoResult`).
     * @details 받는 쪽이 되감기 기록을 가지면 손으로 빼지 않는다 — 기록에 넘겨받은 것이 남아 다음 걸음이 되살린다. 그 기록이 넘겨받기 전으로 돌아갔을 때만
     *          `Undone` 이고(`RewindComponent::hasRevertedTransfer`), 예산이 다했거나 막혀 돌아가지 못하면 `NotYet` 이라 내용이 한 곳에만 남는다.
     *          받는 쪽은 포인터가 아니라 핸들로 쥔다. 새로 세운 것을 없앨 때는 @p key 로 `removeGameObject` 를 부른다(그것의 파괴 취소에 다시 맡기지 않는다).
     */
    using DestroyUndo = Delegate<DestroyUndoResult( GameObjectManager&, const ObjectRemovalKey& key )>;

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

        static constexpr bool kTickReadSafe = true; ///< 병렬 틱이 `isDestroyHeld` 를 읽는다(원자 깃발). 맡기(`handleDestroy`)는 병렬 틱에서 오지 않는다(`StructuralChangeBuffer::assertDestroyOutsideParallelTick`)

        virtual ~IDestroyHandler() = default;

        /** @brief 파괴를 맡았으면 true 입니다. false 면 평소대로 지웁니다. */
        [[nodiscard]] virtual bool handleDestroy() const = 0;
        /** @brief 맡은 파괴를 아직 확정하지 않았으면 true 입니다(`GameObject::isDestroyed`). */
        [[nodiscard]] virtual bool isDestroyHeld() const = 0;
        /** @brief 방금 맡은 파괴의 되돌림을 받습니다(`destroyGameObjectAfterTransfer`, 게임 스레드). */
        virtual void holdDestroyUndo( DestroyUndo undo ) const = 0;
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
        void               holdDestroyUndo( DestroyUndo undo ) const override { _owner->holdDestroyUndo( std::move( undo ) ); }

    private:
        InterfacePortOwner<TOwner> _owner;
    };
} // namespace sw
