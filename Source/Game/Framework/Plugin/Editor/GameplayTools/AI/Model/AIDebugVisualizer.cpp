/**
 * @file AIDebugVisualizer.cpp
 * @brief 뷰포트 시각화 ai_debug(툴바 "AI")입니다. AI 조종자마다 감각(시야 부채꼴 · 주변 원 · 기억한 대상), 경로, 판단 상태 글을 모읍니다(언리얼 Gameplay Debugger 의 Perception · BehaviorTree · Navmesh 칸).
 * @details 조종자는 플레이를 시작할 때 빙의하므로 플레이 중에만 나온다. "선택만" 토글(`debug_selected_only`)이 켜져 있으면 고른 폰이나 조종자 것만 그린다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Data/Reflection/PrivateField.h"
#include "Dev/Engine/World/Navigation/NavDebugViewSubsystem.h"
#include "Dev/Engine/World/Scene/DevSceneIterationAccess.h"

#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/Visualizer/EditorVisualizerDrawList.h"
#include "Editor/Viewport/Model/Visualizer/EditorVisualizerGeometryUtil.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"

#include "Game/Framework/Runtime/Character/AI/AIPerception.h"
#include "Game/Framework/Runtime/Character/AI/AIStimulusSourceComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/AIControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kAIDebugVisualizerField{};
        template <>
        constexpr PrivateField<&AIControllerComponent::_moveStatus> kAIDebugVisualizerField<struct MoveStatus>{};

        struct AIDebugVisualizerInternal
        {
            static constexpr int32   kVisualizerOrder    = 130; ///< 내비메시(120) 다음
            static constexpr uint32  kArcSegmentCount    = 16;
            static constexpr uint32  kCircleSegmentCount = 24;
            static constexpr float32 kTargetCrossArm     = 0.25f;
            static constexpr float32 kStateTextHeight    = 2.2f; ///< 발 위 글자 높이(m)
            static constexpr float4  kSightColor{ 0.35f, 0.9f, 0.45f, 0.9f };
            static constexpr float4  kLoseSightColor{ 0.35f, 0.9f, 0.45f, 0.35f };
            static constexpr float4  kSeenColor{ 1.0f, 0.25f, 0.2f, 1.0f };
            static constexpr float4  kHeardColor{ 1.0f, 0.65f, 0.15f, 1.0f };
            static constexpr float4  kRememberedColor{ 0.6f, 0.6f, 0.6f, 1.0f };
            static constexpr float4  kNoiseColor{ 1.0f, 0.65f, 0.15f, 0.6f };
            static constexpr float4  kPathColor{ 0.3f, 0.6f, 1.0f, 1.0f };

            static EditorVisualizerLine makeLine( const float4& color, EditorVisualizerStatSlot slot )
            {
                EditorVisualizerLine line{};
                line._color    = color;
                line._statSlot = slot;
                return line;
            }

            static void appendSense( const AIControllerComponent::SenseView& sense, const float3& feet, float32 yaw, EditorVisualizerDrawList& outDrawList )
            {
                if ( sense._pPerception == nullptr )
                    return;
                const AIPerceptionSettings& settings = sense._pPerception->getSettings();
                const float3                eye      = feet + float3{ 0.0f, sense._eyeHeight, 0.0f };
                const float32               half     = settings._sightHalfAngle.radians();
                EditorVisualizerLine        line     = makeLine( kSightColor, EditorVisualizerStatSlot::AISense );
                line._from                           = eye;
                for ( const float32 edge : { yaw - half, yaw + half } )
                {
                    line._to = eye + OrientationUtil::computeForward( edge ) * settings._sightRange;
                    outDrawList.addLine( line );
                }
                EditorVisualizerGeometryUtil::appendArc( outDrawList._listLine, eye, settings._sightRange, yaw - half, 2.0f * half, kArcSegmentCount, line );
                if ( settings._loseSightRange > settings._sightRange )
                {
                    const EditorVisualizerLine lose = makeLine( kLoseSightColor, EditorVisualizerStatSlot::AISense );
                    EditorVisualizerGeometryUtil::appendArc( outDrawList._listLine, eye, settings._loseSightRange, yaw - half, 2.0f * half, kArcSegmentCount, lose );
                }
                EditorVisualizerGeometryUtil::appendArc( outDrawList._listLine, eye, settings._peripheralRange, 0.0f, MathUtil::kTwoPi, kCircleSegmentCount, line );

                for ( const AIPerceivedTarget& target : sense._pPerception->getTargets() )
                {
                    float4 color = kRememberedColor;
                    if ( target._bSeen == SW_TRUE )
                        color = kSeenColor;
                    else if ( target._bHeard == SW_TRUE )
                        color = kHeardColor;
                    EditorVisualizerLine memory = makeLine( color, EditorVisualizerStatSlot::AISense );
                    memory._from                = eye;
                    memory._to                  = target._lastKnownPosition;
                    outDrawList.addLine( memory );
                    EditorVisualizerGeometryUtil::appendCross( outDrawList._listLine, target._lastKnownPosition, kTargetCrossArm, memory );
                }
            }

            /**
             * @brief 내비 에이전트가 없으면 목적지까지 곧은 선, 있으면 선택만 볼 때 다음 모퉁이를 거쳐 목적지까지 긋습니다. 전체를 볼 때의 에이전트 경로는 `NavDebugViewSubsystem::drawLines` 가 냅니다.
             * @details shortcut: 모퉁이 전부는 `drawLines` 만 낸다. 고른 에이전트의 전체 경로가 필요해지면 `NavDebugViewSubsystem` 에 에이전트 하나짜리 출구를 더한다.
             */
            static void appendPath( const EditorViewportVisualizerArgs& args, const AIControllerComponent& controller, const PawnComponent& pawn, const float3& feet,
                                    EditorVisualizerDrawList& outDrawList )
            {
                EditorVisualizerLine         line   = makeLine( kPathColor, EditorVisualizerStatSlot::AIPath );
                const NavMeshAgentComponent* pAgent = pawn.getOwner().getComponent<NavMeshAgentComponent>();
                if ( pAgent != nullptr )
                {
                    if ( args._bSelectedOnly == false || pAgent->hasDestination() == false )
                        return;
                    line._from = pAgent->getAgentPosition();
                    line._to   = pAgent->getNextCorner();
                    outDrawList.addLine( line );
                    line._from = line._to;
                    line._to   = pAgent->getDestination();
                    outDrawList.addLine( line );
                    return;
                }
                if ( controller.hasDestination() == false )
                    return;
                line._from = feet;
                line._to   = controller.getDestination();
                outDrawList.addLine( line );
            }

            static void gather( const EditorViewportVisualizerArgs& args, EditorVisualizerDrawList& outDrawList )
            {
                if ( args._pObjectManager == nullptr )
                    return;
                const GameObjectManager& manager = *args._pObjectManager;
                manager.forEachComponentOfType<AIControllerComponent>( DevSceneIterationAccess::getKey(), [&]( const AIControllerComponent* pController )
                {
                    const PawnComponent* pPawn = pController->findPawn();
                    if ( pPawn == nullptr || EditorVisualizerDrawList::isDebugTarget( args, pPawn->getOwner(), &pController->getOwner() ) == false )
                        return;
                    const SceneComponent* pScene = pPawn->findOwnerScene();
                    if ( pScene == nullptr )
                        return;
                    const float3 feet = pScene->getWorldPosition();
                    appendSense( pController->findSense(), feet, pPawn->getIntent()._controlYaw, outDrawList );
                    appendPath( args, *pController, *pPawn, feet, outDrawList );

                    EditorVisualizerDrawList::Text text{};
                    text._position = feet + float3{ 0.0f, kStateTextHeight, 0.0f };
                    text._statSlot = EditorVisualizerStatSlot::AIState;
                    fixed_string<constant::buffer::kMax256> label;
                    formatstring( label, "%#\n%# / %#", pPawn->getOwner().getName().c_str(), pController->getStateName().empty() ? "none" : pController->getStateName().c_str(), EnumNameCache::getEnumName( kAIDebugVisualizerField<MoveStatus>.read( *pController ) ) );
                    text._text = label.c_str();
                    outDrawList._listText.push_back( std::move( text ) );
                } );
                manager.forEachComponentOfType<AIStimulusSourceComponent>( DevSceneIterationAccess::getKey(), [&]( const AIStimulusSourceComponent* pSource )
                {
                    const SceneComponent* pScene  = pSource->findOwnerScene();
                    const bool            bSilent = pSource->getNoiseRadius() <= 0.0f || pScene == nullptr;
                    if ( bSilent || EditorVisualizerDrawList::isDebugTarget( args, pSource->getOwner() ) == false )
                        return;
                    EditorVisualizerGeometryUtil::appendArc( outDrawList._listLine, pScene->getWorldPosition(), pSource->getNoiseRadius(), 0.0f, MathUtil::kTwoPi, kCircleSegmentCount,
                                                             makeLine( kNoiseColor, EditorVisualizerStatSlot::AISense ) );
                } );

                if ( args._bSelectedOnly == false )
                {
                    EditorVisualizerLineSink sink{ outDrawList, EditorVisualizerStatSlot::AIPath };
                    manager.getSubsystem<NavDebugViewSubsystem>().drawLines( sink, NavDebugDrawFlag::Path );
                }
            }
        };
    } // namespace

    SW_EDITOR_REGISTER( EditorVisualizerRegistration, AIDebug, { "ai_debug", AIDebugVisualizerInternal::kVisualizerOrder }, SW_EDITOR_ICON_NAME( "AI" ), false,
                        SW_LOCKEYREF( "EdPluginVisualizer", "AIDebugLabel" ), SW_LOCKEYREF( "EdPluginVisualizer", "AIDebugTip" ), &AIDebugVisualizerInternal::gather );
} // namespace sw::editor
