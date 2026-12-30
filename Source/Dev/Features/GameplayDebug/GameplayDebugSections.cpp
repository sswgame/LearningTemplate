/**
 * @file GameplayDebugSections.cpp
 * @brief 디버그 HUD 섹션 `gameplay` — 게임플레이 컴포넌트의 종류별 수와 대상 AI 의 판단을 적고, 목적지 · 감각 · 트리거를 월드에 그립니다.
 * @details 에디터의 AI 시각화(`AIDebugVisualizer`)는 편집 뷰포트에만 그린다. 이 섹션은 게임 화면 쪽이다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/vector.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/Duration.h"

#include "Dev/Tools/Console/Interface/DebugHUDCountTable.h"
#include "Dev/Tools/Console/Interface/DebugHUDRegistrySubsystem.h"
#include "Dev/Tools/Console/Interface/DebugHUDSectionWriter.inl"
#include "Dev/Tools/Console/Interface/GameplayDebugTarget.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"
#include "Dev/Tools/World/Interface/DevSceneIterationAccess.h"

#include "Engine/Rendering/Graphics/DebugDraw/IDebugDrawQueue.h"
#include "Engine/Rendering/VFX/VFXComponent.h"
#include "Engine/Rendering/Visual/Component/LightComponent.h"
#include "Engine/World/Character/Hit/RagdollComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"
#include "Game/Framework/Runtime/Character/AI/AIPerception.h"
#include "Game/Framework/Runtime/Character/Control/Controller/AIControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kGameplayDebugField{};
        template <>
        constexpr PrivateField<&AIControllerComponent::_moveStatus> kGameplayDebugField<struct MoveStatus>{};

        struct GameplayDebugSectionsInternal
        {
            static constexpr int32   kSectionOrder  = 46;
            static constexpr float32 kSensedRadius  = 0.3f; ///< 감지한 대상 자리에 그리는 구의 반지름(m)
            static constexpr float32 kTriggerHeight = 1.0f; ///< 트리거 자리 위(m)에 글을 띄운다

            static inline const float4 kDestinationColor{ 0.2f, 0.4f, 1.0f, 1.0f };
            static inline const float4 kRangeColor{ 0.5f, 0.5f, 0.5f, 1.0f };
            static inline const float4 kSeenColor{ 1.0f, 0.2f, 0.2f, 1.0f };
            static inline const float4 kRememberedColor{ 1.0f, 0.9f, 0.2f, 1.0f };
            static inline const float4 kTriggerColor{ 0.3f, 1.0f, 0.3f, 1.0f };

            template <typename TComponent>
            static void writeCount( DebugHUDSectionWriter& writer, const GameObjectManager& manager, string_view label )
            {
                uint32 count = 0;
                manager.forEachComponentOfType<TComponent>( writer.getSceneIterationKey(), [&count]( const TComponent* /*pComponent*/ )
                { ++count; } );
                writer.addLineFormat( label, "%#", count );
            }

            /** @brief 디버그 대상(폰이나 조종자 오브젝트)의 AI 조종자입니다. 없으면 nullptr 입니다. */
            static const AIControllerComponent* findTargetController( const SceneIterationKey& key, const GameObjectManager& manager )
            {
                const GameObject* const pTarget = GameplayDebugTarget::findTargetObject( manager );
                if ( pTarget == nullptr )
                    return nullptr;
                const AIControllerComponent* pFound = nullptr;
                manager.forEachComponentOfType<AIControllerComponent>( key, [pTarget, &pFound]( const AIControllerComponent* pController )
                {
                    const PawnComponent* const pPawn       = pController->findPawn();
                    const bool                 bTargetPawn = pPawn != nullptr && &pPawn->getOwner() == pTarget;
                    if ( bTargetPawn || &pController->getOwner() == pTarget )
                        pFound = pController;
                } );
                return pFound;
            }

            /** @brief @p TComponent 를 가진 오브젝트마다 누르면 대상이 되는 줄을 적습니다(번호순 — 순회 차례는 실행마다 다르다). */
            template <typename TComponent>
            static void writeObjects( DebugHUDSectionWriter& writer, const GameObjectManager& manager, string_view type )
            {
                vector<const GameObject*> listObject;
                manager.forEachComponentOfType<TComponent>( writer.getSceneIterationKey(), [&listObject]( const TComponent* pComponent )
                { listObject.push_back( &pComponent->getOwner() ); } );
                VectorUtil::sort( listObject, []( const GameObject* pLhs, const GameObject* pRhs )
                { return pLhs->getObjectID() < pRhs->getObjectID(); } );
                for ( const GameObject* const pObject : listObject )
                {
                    writer.addObjectLine( pObject->getName().c_str(), type, pObject->getHandle() );
                }
            }

            /** @brief 기믹을 종류별로 세고, 꺼진 것(계층에서 비활성)과 틱이 없는 것(사건으로만 도는 것)을 따로 셉니다. */
            static void writeGimmickTypes( DebugHUDSectionWriter& writer, const GameObjectManager& manager )
            {
                DebugHUDCountTable tableType;
                DebugHUDCountTable tableState;
                manager.forEachComponentOfType<GimmickComponent>( writer.getSceneIterationKey(), [&tableType, &tableState]( const GimmickComponent* pGimmick )
                {
                    tableType.add( pGimmick->getTypeName().c_str() );
                    if ( pGimmick->isActiveInHierarchy() == false )
                        tableState.add( "off" );
                    else
                        tableState.add( pGimmick->canEverTick() ? "on" : "sleeping" );
                } );
                tableType.write( writer, "gimmick type" );
                tableState.write( writer, "gimmick state" );
            }

            static void writeGameplay( DebugHUDSectionWriter& writer )
            {
                const GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                {
                    writer.addLine( "scene", "none" );
                    return;
                }
                writeCount<PawnComponent>( writer, *pManager, "pawns" );
                writeCount<AIControllerComponent>( writer, *pManager, "ai controllers" );
                writeCount<GimmickComponent>( writer, *pManager, "gimmicks" );
                writeCount<InteractableComponent>( writer, *pManager, "interactables" );
                writeCount<TriggerComponent>( writer, *pManager, "triggers" );
                writeCount<RagdollComponent>( writer, *pManager, "ragdolls" );
                writeCount<LightComponent>( writer, *pManager, "lights" );
                writeCount<VFXComponent>( writer, *pManager, "effects" );
                writeGimmickTypes( writer, *pManager );
                writer.setRemainingLineLimit( GameplayDebugTarget::kMaxLines );
                writeObjects<PawnComponent>( writer, *pManager, "pawn" );
                writeObjects<GimmickComponent>( writer, *pManager, "gimmick" );

                const AIControllerComponent* const pController = findTargetController( writer.getSceneIterationKey(), *pManager );
                if ( pController == nullptr )
                    return;
                writer.addLine( "target state", pController->getStateName().empty() ? string_view{ "none" } : pController->getStateName().view() );
                writer.addLine( "target move", string_view{ EnumNameCache::getEnumName( kGameplayDebugField<MoveStatus>.read( *pController ) ) } );
                const AIControllerComponent::SenseView sense = pController->findSense();
                if ( sense._pPerception != nullptr )
                    writer.addLineFormat( "target perceives", "%#", static_cast<uint32>( sense._pPerception->getTargets().size() ) );
            }

            /** @brief 대상 AI 가 가는 곳(파랑)과 기억한 대상(보이면 빨강, 놓쳤으면 노랑)을 그립니다. */
            static void drawController( const DebugHUDSectionDraw& draw, const AIControllerComponent& controller )
            {
                const PawnComponent* const  pPawn = controller.findPawn();
                const SceneComponent* const pRoot = pPawn != nullptr ? pPawn->findOwnerScene() : nullptr;
                if ( pRoot == nullptr )
                    return;
                const float3 position = pRoot->getWorldPosition();
                if ( controller.hasDestination() )
                    draw._queue.drawArrow( position, controller.getDestination(), kDestinationColor, Duration::zero(), {} );
                const AIControllerComponent::SenseView sense = controller.findSense();
                if ( sense._pPerception == nullptr )
                    return;
                const float3 eye = position + float3( 0.0f, sense._eyeHeight, 0.0f );
                draw._queue.drawSphere( eye, sense._pPerception->getSettings()._peripheralRange, kRangeColor, Duration::zero(), {} );
                for ( const AIPerceivedTarget& target : sense._pPerception->getTargets() )
                {
                    const float4& color = target._bSeen == SW_TRUE ? kSeenColor : kRememberedColor;
                    draw._queue.drawLine( eye, target._lastKnownPosition, color, Duration::zero(), {} );
                    draw._queue.drawSphere( target._lastKnownPosition, kSensedRadius, color, Duration::zero(), {} );
                }
            }

            static void drawGameplay( const DebugHUDSectionDraw& draw )
            {
                const GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                    return;
                const SceneIterationKey            key         = DevSceneIterationAccess::getKey();
                const AIControllerComponent* const pController = findTargetController( key, *pManager );
                if ( pController != nullptr )
                    drawController( draw, *pController );
                pManager->forEachComponentOfType<TriggerComponent>( key, [&draw]( const TriggerComponent* pTrigger )
                {
                    const SceneComponent* const pRoot = pTrigger->findOwnerScene();
                    if ( pRoot == nullptr )
                        return;
                    fixed_string<constant::buffer::kMax256> label;
                    formatstring( label, "%# fired %#", pTrigger->getOwnerName().c_str(), pTrigger->getFireCount() );
                    draw._queue.drawText( pRoot->getWorldPosition() + float3( 0.0f, kTriggerHeight, 0.0f ), label.view(), kTriggerColor, Duration::zero(), {} );
                } );
            }
        };
    } // namespace

    SW_DEBUG_HUD_CATEGORY( gameplay, "gameplay", "Gameplay objects and target AI", GameplayDebugSectionsInternal::kSectionOrder, DebugHUDSectionFlag::None,
                           &GameplayDebugSectionsInternal::writeGameplay, &GameplayDebugSectionsInternal::drawGameplay, nullptr );
} // namespace sw
