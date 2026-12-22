/**
 * @file PhysicsShapeVisualizer.cpp
 * @brief 강체(RigidBody · RigidBody2D)의 충돌 셰이프를 뷰포트 와이어프레임 도형 값으로 모읍니다 — 편집 중에도, 플레이 중에도 같은 셰이프 목록에서 모읍니다.
 * @details 그리기는 `EditorViewportVisualizer::drawAll` 이 값만 보고 한다. 고른 강체의 셰이프 크기 손잡이는 선언형 모양(`property_shapes`, `PhysicsShapeDesc3D` 의 `Shape=` 메타)이다.
 */
#include "pch.h"

#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/Visualizers/EditorVisualizerDrawList.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Component/RigidBody2DComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/IPhysicsDebugRenderer.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw::editor
{
    namespace
    {
        struct PhysicsShapeVisualizer
        {
            /** @brief 시각화 토글의 툴바 순서입니다. */
            static constexpr int32 kVisualizerOrder = 110;

            /**
             * @brief 3D 강체의 셰이프를 바디의 월드 자세와 배율로 그립니다.
             * @details 물리 씬은 플레이에서만 바디를 만든다. 그래서 씬의 `drawDebug` 대신 컴포넌트의 셰이프 목록(`getShapes`)에서 그린다 — 월드 배율을 먹이는 규칙
             *          (`PhysicsComponent::makeScaledShape`)이 바디를 만들 때와 같아 보이는 모양이 곧 물리가 판정하는 모양이다.
             */
            static void drawBody3D( IPhysicsDebugRenderer& renderer, const RigidBodyComponent& body )
            {
                float3     position{};
                quaternion rotation{};
                float3     scale{};
                if ( PhysicsComponent::readWorldPose( body, position, rotation, scale ) == false )
                    return; // 배율 0 — 물리도 짓지 않는 셰이프다
                const float4 color = IPhysicsDebugRenderer::getBodyColor( static_cast<uint8>( body.getBodyType() ), body.isSleeping(), body.isTrigger() );
                for ( const PhysicsShapeDesc3D& shape : body.getShapes() )
                {
                    IPhysicsDebugRenderer::drawShape3D( renderer, PhysicsComponent::makeScaledShape( shape, scale ), position, rotation, color );
                }
            }

            /** @brief 2D 강체의 셰이프를 바디의 월드 자세(XY 와 Z 축 둘레 각)와 배율로 그립니다. */
            static void drawBody2D( IPhysicsDebugRenderer& renderer, const RigidBody2DComponent& body )
            {
                float3     position{};
                quaternion rotation{};
                float3     scale{};
                if ( PhysicsComponent::readWorldPose( body, position, rotation, scale ) == false )
                    return; // 배율 0 — 물리도 짓지 않는 셰이프다
                const float4  color = IPhysicsDebugRenderer::getBodyColor( static_cast<uint8>( body.getBodyType() ), body.isSleeping(), body.isTrigger() );
                const float32 angle = PhysicsComponent::getAngle2D( rotation );
                for ( const PhysicsShapeDesc2D& shape : body.getShapes() )
                {
                    IPhysicsDebugRenderer::drawShape2D( renderer, PhysicsComponent::makeScaledShape( shape, scale ), float2{ position._x, position._y }, angle,
                                                        color );
                }
            }

            static void gather( const EditorViewportVisualizerArgs& args, EditorVisualizerDrawList& outDrawList )
            {
                if ( args._pObjectManager == nullptr )
                    return;
                EditorVisualizerLineSink sink{ outDrawList, EditorVisualizerStatSlot::PhysicsShape };
                // 씬 전체를 훑지 않고 물리 레지스트리의 바디 단계만 본다(빌보드 · 카메라 시각화와 같은 방식).
                const TypeInfo*              pBody3DType = findStaticType<RigidBodyComponent>();
                const TypeInfo*              pBody2DType = findStaticType<RigidBody2DComponent>();
                const ScenePhysicsSubsystem& physics     = args._pObjectManager->getSubsystem<ScenePhysicsSubsystem>();
                for ( PhysicsComponent* pComponent : physics.getComponents( PhysicsComponentPhase::Body ) )
                {
                    const GameObject* pObject     = pComponent->getOwner();
                    const bool        bSkipObject = pComponent->isActiveInHierarchy() == false || pComponent->isPendingDestroy() || pObject == nullptr ||
                                             pObject->isActiveInHierarchy() == false || pObject->isRenderHidden();
                    if ( bSkipObject )
                        continue;
                    const RigidBodyComponent* pBody3D = castTo<RigidBodyComponent>( pComponent, pBody3DType );
                    if ( pBody3D != nullptr )
                    {
                        drawBody3D( sink, *pBody3D );
                    }
                    else
                    {
                        const RigidBody2DComponent* pBody2D = castTo<RigidBody2DComponent>( pComponent, pBody2DType );
                        if ( pBody2D != nullptr )
                            drawBody2D( sink, *pBody2D );
                    }
                }
            }
        };
    } // namespace

    SW_EDITOR_VISUALIZER_GATHER( PhysicsShapes, "physics_shapes", PhysicsShapeVisualizer::kVisualizerOrder, SW_EDITOR_ICON_NAME( "Collider" ),
                                 SW_LOCKEYREF( "EdVisualizer", "PhysicsShapesLabel" ), SW_LOCKEYREF( "EdVisualizer", "PhysicsShapesTip" ), false, &PhysicsShapeVisualizer::gather );
} // namespace sw::editor
