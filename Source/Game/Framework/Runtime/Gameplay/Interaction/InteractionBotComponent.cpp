#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionBotComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/InteractorComponent.h"

namespace sw
{
    InteractionBotComponent::InteractionBotComponent( GameObject& owner )
        : Component{ owner }
        , _bHeld{ SW_FALSE }
    {
    }

    void InteractionBotComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &InteractionBotComponent::advanceStep );
    }

    void InteractionBotComponent::advanceStep()
    {
        InteractorComponent* const pInteractor = getOwner().getComponent<InteractorComponent>(); // 자기 오브젝트만 만진다
        if ( pInteractor == nullptr )
            return;
        const bool bVisible = pInteractor->getPrompt()._bVisible == SW_TRUE;
        const bool bDropped = _bHeld == SW_TRUE && pInteractor->isInteracting() == false; // 지난 걸음에 눌렀는데 진행이 없다 — 끝났거나 끊겼다
        const bool bWaiting = bVisible && bDropped == false;
        _waited             = bWaiting ? _waited + kTickInterval.toSecondsFloat32() : 0.0f;
        const bool bHold    = bWaiting && _waited >= _reactionDelay.toSecondsFloat32();
        _bHeld              = bHold ? SW_TRUE : SW_FALSE;
        pInteractor->setInput( bHold );
    }
} // namespace sw
