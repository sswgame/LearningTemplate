/**
 * @file InteractionDebugSections.cpp
 * @brief 상호작용 · 공간 효과 진단(HUD 섹션 `interaction`)입니다 — 대상(하는 쪽)에게 보이는 상호작용마다 판정 결과(시작 가능 · 거부 사유)와 거리,
 *        그리고 지역 볼륨마다 안에 있는 개체 수(지역의 위치 값 · 모듈은 섹션 `zone`). 읽기만 한다.
 * @details 판정은 `InteractableComponent::findBlockReason`(정의 · 꺼짐 · 쿨다운 · 필수 태그 · 금지 태그)과 같은 함수라 디버거와 실제 판정이 갈리지 않는다.
 *          거리는 정의의 최대 거리와 함께 보인다(각 · 시야는 고르는 쪽의 판정이라 여기서 다시 계산하지 않는다).
 */
#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Dev/Tools/Automation/Interface/AutomationComponentWatch.h"
#include "Dev/Tools/Console/Interface/DebugHUDRegistrySubsystem.h"
#include "Dev/Tools/Console/Interface/DebugHUDSectionWriter.inl"
#include "Dev/Tools/Console/Interface/GameplayDebugTarget.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractorComponent.h"
#include "Game/Framework/Runtime/Gameplay/Zone/ZoneVolumeComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kInteractionDebugField{};
        template <>
        constexpr PrivateField<&ZoneVolumeComponent::_tracker> kInteractionDebugField<struct Tracker>{};
        template <>
        constexpr PrivateField<&InteractableComponent::_cooldownLeft> kInteractionDebugField<struct CooldownLeft>{};

        struct InteractionDebugSectionsInternal
        {
            static float3 findWorldPosition( const GameObject& object )
            {
                const SceneComponent* const pScene = object.getPrimarySceneComponent();
                return pScene != nullptr ? pScene->getWorldMatrix().getTranslation() : float3{};
            }

            static void writeInteraction( DebugHUDSectionWriter& writer )
            {
                const GameObjectManager* const   pManager    = engine::ActiveSceneUtil::findActiveObjectManager();
                const InteractorComponent* const pInteractor = pManager != nullptr ? GameplayDebugTarget::findTargetOrLowestIDComponent<InteractorComponent>( writer.getSceneIterationKey(), *pManager ) : nullptr;
                const GameObject* const          pOwner      = pInteractor != nullptr ? &pInteractor->getOwner() : nullptr;
                if ( pManager == nullptr )
                {
                    writer.addLine( "scene", "none" );
                    return;
                }
                writer.addLine( "interactor", pOwner != nullptr ? pOwner->getName().view() : string_view( "none (no interactor in the active scene)" ) );
                writer.setRemainingLineLimit( GameplayDebugTarget::kMaxLines - 1 ); // 첫 줄(interactor)을 뺀 몫
                const ComponentRegistry& registry = pManager->getComponentRegistry();
                for ( const InteractableComponent* pInteractable : registry.getAll<InteractableComponent>() )
                {
                    const GameObject&                        owner = pInteractable->getOwner();
                    const InteractionDef* const              pDef  = pInteractable->getDefinition();
                    StringBuilder<constant::buffer::kMax256> value;
                    value.append( pOwner != nullptr ? EnumNameCache::getEnumName( pInteractable->findBlockReason( *pOwner ) ) : "-" );
                    const float32 cooldownLeft = kInteractionDebugField<CooldownLeft>.read( *pInteractable ).getRemaining();
                    if ( cooldownLeft > 0.0f )
                        value.appendFormat( " %#s", cooldownLeft );
                    if ( pOwner != nullptr && pDef != nullptr )
                    {
                        const float32 distance = ( findWorldPosition( owner ) - findWorldPosition( *pOwner ) ).getLength();
                        value.appendFormat( " dist %#/%#", distance, pDef->_maxDistance );
                    }
                    fixed_string<constant::buffer::kMax256> label;
                    if ( pDef != nullptr )
                        formatstring( label, "use %# (%#)", owner.getName().c_str(), pDef->_id.c_str() );
                    else
                        formatstring( label, "use %#", owner.getName().c_str() );
                    writer.addLine( label.view(), value.view() );
                }
                for ( const ZoneVolumeComponent* pVolume : registry.getAll<ZoneVolumeComponent>() )
                {
                    const GameObject&                       ownerObject = pVolume->getOwner();
                    fixed_string<constant::buffer::kMax256> label;
                    formatstring( label, "volume %#", ownerObject.getName().c_str() );
                    writer.addLineFormat( label.view(), "%# inside", static_cast<uint64>( kInteractionDebugField<Tracker>.read( *pVolume ).getOccupants().size() ) );
                }
            }
        };
    } // namespace

    SW_DEBUG_HUD_SECTION( interaction, "interaction", "Interactions and effect volumes", 280, DebugHUDSectionFlag::None, &InteractionDebugSectionsInternal::writeInteraction );
} // namespace sw
