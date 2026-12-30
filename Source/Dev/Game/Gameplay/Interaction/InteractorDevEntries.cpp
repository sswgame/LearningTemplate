#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Character/Movement/MovementConstraint.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractorComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kInteractorField{};
        template <>
        constexpr PrivateField<&InteractorComponent::_focus> kInteractorField<struct Focus>{};
    } // namespace

    /**
     * @struct InteractorDevEntries
     * @brief `InteractorComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct InteractorDevEntries final : DevEntryExtension<InteractorDevEntries, InteractorComponent>
    {
        REFLECT_BODY();

        /** @brief 진행 중인 반응 단계가 지금 누를 때인지입니다(`InteractionSession::isReactionOpen`). */
        FUNCTION( Watch = "Interaction.ReactionOpen", Tooltip = "1 while the interactor's reaction step window is open" )
        bool isReactionOpen() const { return getTarget().getSession().isReactionOpen(); }
        /** @brief 고른 대상 오브젝트의 이름입니다. 없으면 `none` 입니다. */
        FUNCTION( Watch = "Interaction.Focus", Tooltip = "Name of the object the interactor on target focuses, none without one" )
        string describeFocus() const
        {
            const GameObjectManager* pManager = getTarget().findManager();
            const GameObject*        pFocus   = pManager != nullptr ? pManager->resolveGameObject( kInteractorField<Focus>.read( getTarget() ) ) : nullptr;
            return pFocus != nullptr ? string( pFocus->getName().c_str() ) : string( "none" );
        }
        /** @brief 진행 중인 단계의 입력 방식 이름(`InteractionInputMode`)입니다. 진행 중이 아니면 `none` 입니다. */
        FUNCTION( Watch = "Interaction.StepMode", Tooltip = "Input mode of the interaction step the interactor on target is in, none when idle" )
        string describeStepMode() const
        {
            const InteractionStepDef* pStep = getTarget().getSession().getStep();
            return pStep != nullptr ? string( EnumNameCache::getEnumName( pStep->_mode ) ) : string( "none" );
        }
    };
} // namespace sw

#include "InteractorDevEntries.cpp.gen.inl"
