#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Log/Logger.h"

#include "Engine/Gameplay/Sequencer/SequenceAsset.h"
#include "Engine/Gameplay/Sequencer/SequencePlayerComponent.h"
#include "Engine/Gameplay/Sequencer/SequenceTimelineUtil.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class SequenceAppearanceComponent
     * @brief 같은 오브젝트의 `SequencePlayerComponent` 가 알리는 외형 항목을 받아, 항목의 대상 오브젝트가 입은 외형 프리셋을 `_preset` 으로 바꿉니다.
     * @details 시드는 대상이 쥔 값을 그대로 둔다(같은 캐릭터가 프리셋만 갈아입는다). 대상은 항목의 바인딩이 묶인 오브젝트다(이벤트가 싣고 온다).
     *          대상이 없거나 외형 컴포넌트가 없으면 오류를 남기고 아무것도 바꾸지 않는다 — 항목은 읽을 때 바인딩 · 프리셋이 있음을 확인했지만(`SequenceAsset`),
     *          대상이 살아 있는지는 재생할 때 알 수 있다.
     */
    REFLECT( Category = "Cinematics", DisplayName = "Sequence Appearance", Tooltip = "Routes the sequence player's appearance items to the target object's character appearance preset" )
    class SequenceAppearanceComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit SequenceAppearanceComponent( GameObject& owner );
        ~SequenceAppearanceComponent() override = default;

        /** @brief 같은 오브젝트의 시퀀스 플레이어에 이벤트 델리게이트를 등록합니다. */
        void onBeginPlay() override;
        /** @brief 이벤트 델리게이트를 뗍니다. */
        void onEndPlay() override;

        /** @brief 외형 항목이면 대상 오브젝트의 외형 컴포넌트에 프리셋을 줍니다. 다른 항목은 무시합니다. 대상 · 외형 컴포넌트가 없으면 오류를 남깁니다. 시퀀스 플레이어가 부릅니다. */
        void handleSequenceEvent( const SequencePlayerComponent::FiredEvent& event );

    private:
        Subscription _eventSubscription; ///< 시퀀스 플레이어의 이벤트 구독. 플레이어가 먼저 사라지면 무효가 된다
    };

    SequenceAppearanceComponent::SequenceAppearanceComponent( GameObject& owner )
        : Component{ owner }
        , _eventSubscription{}
    {
    }

    void SequenceAppearanceComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        SequencePlayerComponent* pPlayer = getOwner().getComponent<SequencePlayerComponent>();
        if ( pPlayer == nullptr )
        {
            SW_LOG_WARNING_ID( "SequenceAppearance.SequenceAppearanceNoSequencePlayerComponent", "Sequence appearance on '%#' has no SequencePlayerComponent next to it - it hears nothing", getOwnerName().c_str() );
            return;
        }
        _eventSubscription = pPlayer->registerSequenceEvent(
            SW_DELEGATE_METHOD( SequencePlayerComponent::OnSequenceEventDelegate, &SequenceAppearanceComponent::handleSequenceEvent, this ) );
    }

    void SequenceAppearanceComponent::onEndPlay()
    {
        _eventSubscription.reset();
        Component::onEndPlay();
    }

    void SequenceAppearanceComponent::handleSequenceEvent( const SequencePlayerComponent::FiredEvent& event )
    {
        const SequenceTrackItem& item     = event._item;
        GameObjectManager*       pManager = findMutableManager();
        if ( item._type != SequenceItemType::Appearance || pManager == nullptr )
            return;
        GameObject*                   pTarget     = pManager->resolveGameObject( event._target );
        CharacterAppearanceComponent* pAppearance = pTarget != nullptr ? pTarget->getComponent<CharacterAppearanceComponent>() : nullptr;
        if ( pAppearance == nullptr )
        {
            SW_LOG_ERROR_ID( "SequenceAppearance.SequenceItemWantsPreset", "Sequence item '%#' wants preset '%#' on binding %# but the object %#", item._name.c_str(), item._preset.c_str(), item._binding,
                             pTarget == nullptr ? "is not bound or no longer exists" : "has no CharacterAppearanceComponent" );
            return;
        }
        pAppearance->setPreset( hashed_string{ item._preset.c_str() }, static_cast<uint32>( pAppearance->getSeed() ) );
    }
} // namespace sw

#include "SequenceAppearanceComponent.cpp.gen.inl"
