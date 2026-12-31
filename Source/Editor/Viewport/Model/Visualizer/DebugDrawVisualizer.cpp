/**
 * @file DebugDrawVisualizer.cpp
 * @brief 게임 코드가 `DebugDrawQueueSubsystem` 에 넣은 선 · 구 · 상자 · 화살표 · 글자를 뷰포트 도형 값으로 모읍니다(2D · 3D 뷰 모두). 그리기는 `EditorViewportVisualizer::drawAll`.
 */
#include "pch.h"

#include "Core/Math/MatrixMath.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Client/DebugDraw/DebugDrawOcclusion.h"
#include "Dev/Tools/Console/DebugOverlaySubsystem.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/DebugDraw/DebugDrawQueueSubsystem.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/View/EditorCamera.h"
#include "Editor/Base/Workspace/View/EditorRenderViewSubsystem.h"
#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/EditorViewportToolSubsystem.h"
#include "Editor/Viewport/Model/Visualizer/EditorVisualizerDrawList.h"

#include "Engine/Rendering/Renderer/Frame/View/OcclusionTileSnapshot.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/Component/CameraComponent.h"

namespace sw::editor
{
    namespace
    {
        struct DebugDrawVisualizerInternal
        {
            static constexpr float32 kDemoShapeSpread = 1.5f; ///< 시연 도형의 배치 · 크기(m) · 색 — 상자와 구를 가운데에서 좌우로 띄운다
            static constexpr float4  kDemoBoxColor{ 1.0f, 0.4f, 0.1f, 1.0f };
            static constexpr float32 kDemoSphereRadius = 0.6f;
            static constexpr float4  kDemoSphereColor{ 0.2f, 0.8f, 1.0f, 1.0f };
            static constexpr float32 kDemoArrowHalfLength = 0.6f;
            static constexpr float4  kDemoArrowColor{ 0.3f, 1.0f, 0.3f, 1.0f };
            static constexpr float4  kDemoTextColor{ 1.0f, 1.0f, 0.3f, 1.0f };
            static constexpr uint32  kDemoSeconds  = 10;
            static constexpr float32 kDemoDistance = 6.0f;

            /**
             * @brief 디버그 큐가 확정한 도형을 모읍니다. 구는 대원 셋(2D 뷰는 XY 원 하나)입니다. 그린 수는 그리는 쪽이 센다.
             * @details 큐는 `Engine::endFrame` 이 지난 프레임에 넣은 것을 확정합니다 — 게임 업데이트든 씬 틱이든 넣은 것이 모두 보인다.
             */
            static void gather( const EditorViewportVisualizerArgs& args, EditorVisualizerDrawList& outDrawList )
            {
                outDrawList._bDebugDrawGathered = true;
                if ( args._pDebugDrawQueue == nullptr )
                    return;

                // 펼치는 규칙(구는 축마다 대원 하나, 2D 뷰는 XY 원 하나)은 큐 한 곳에 있다. 게임 뷰 겹치기(DebugDrawCanvasOverlay)와 같은 선분을 그린다.
                vector<DebugLine>& listDebugLine = args._pTools->getDebugLineScratch();
                listDebugLine.clear();
                // 가림 타일은 주 시점 것이다. 게임 뷰가 함께 보이면 씬 뷰는 다른 눈이라 가리지 않는다(`FrameViewports::isSceneViewMain`).
                const EditorRenderViewSubsystem* const pViews         = editor::EditorSubsystem::findSubsystem<EditorRenderViewSubsystem>();
                const bool                             bSceneViewMain = pViews != nullptr && pViews->isViewRequested( EditorViewType::Game ) == false;
                const DebugDrawOcclusion               occlusion( *args._pDebugDrawQueue, bSceneViewMain ? DebugDrawOcclusion::findMainViewSnapshot() : nullptr );
                occlusion.appendVisibleSegments( args._cameraDimension, listDebugLine );
                for ( const DebugLine& debugLine : listDebugLine )
                {
                    EditorVisualizerLine line{};
                    line._from     = debugLine._from;
                    line._to       = debugLine._to;
                    line._color    = debugLine._color;
                    line._statSlot = EditorVisualizerStatSlot::DebugDraw;
                    outDrawList.addLine( line );
                }
                for ( const DebugDrawQueueSubsystem::Text& text : args._pDebugDrawQueue->getVisibleTexts() )
                {
                    if ( occlusion.isOccluded( text._category, text._position ) )
                        continue;
                    outDrawList._listText.push_back( EditorVisualizerDrawList::Text{ text._position, text._color, text._text, EditorVisualizerStatSlot::DebugDraw } );
                }
            }

            /**
             * @brief 씬 뷰 카메라 앞 6 m 에 디버그 도형 네 개(상자, 화살표, 구, 글자)와 오버레이 값 하나를 둡니다. 씬 뷰 시각화와 게임 뷰 HUD 가 동작하는지 눈으로 확인할 때 씁니다.
             */
            static DevCommandResult runDebugDrawDemo( const vector<string>& listArgument )
            {
                uint32     seconds      = DebugDrawVisualizerInternal::kDemoSeconds;
                const bool bSecondsRead = listArgument.empty() || DevCommandRegistrySubsystem::readCountArgument( listArgument[0], seconds );
                if ( bSecondsRead == false )
                    return DevCommandFailure::invalidArguments();
                const CameraComponent* pCamera = EditorCamera::ensure( editor::EditorSceneUtil::getActiveScene() );
                if ( pCamera == nullptr )
                    return DevCommandFailure::invalidArguments();
                DebugDrawQueueSubsystem* pQueue   = &editor::EditorSubsystem::getSubsystem<DebugDrawQueueSubsystem>();
                const float4x4           world    = pCamera->getWorldMatrix();
                const float3             forward  = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, world ).normalized();
                const float3             right    = float3::transformVector( float3{ 1.0f, 0.0f, 0.0f }, world ).normalized();
                const float3             center   = pCamera->getWorldPosition() + forward * DebugDrawVisualizerInternal::kDemoDistance;
                const Duration           duration = Duration::fromSeconds( seconds );
                pQueue->drawBox( center - right * DebugDrawVisualizerInternal::kDemoShapeSpread, float3{ 0.5f, 0.5f, 0.5f }, DebugDrawVisualizerInternal::kDemoBoxColor, duration, "Demo" );
                pQueue->drawSphere( center + right * DebugDrawVisualizerInternal::kDemoShapeSpread, DebugDrawVisualizerInternal::kDemoSphereRadius, DebugDrawVisualizerInternal::kDemoSphereColor, duration, "Demo" );
                pQueue->drawArrow( center - right * DebugDrawVisualizerInternal::kDemoArrowHalfLength, center + right * DebugDrawVisualizerInternal::kDemoArrowHalfLength, DebugDrawVisualizerInternal::kDemoArrowColor, duration, "Demo" );
                pQueue->drawText( center + float3{ 0.0f, 1.0f, 0.0f }, "DebugDrawQueueSubsystem demo", DebugDrawVisualizerInternal::kDemoTextColor, duration, "Demo" );
                editor::EditorSubsystem::getSubsystem<DebugOverlaySubsystem>().setFloat( hashed_string( "debugdraw.demo.seconds" ), duration.toSecondsFloat32() );
                return DevCommandReply::okFormat( "debug draw demo for %# s", seconds );
            }
        };
    } // namespace

    SW_EDITOR_REGISTER( EditorVisualizerRegistration, DebugDraw, { "debug_draw", 300 }, SW_EDITOR_ICON_NAME( "Bug" ), true, SW_LOCKEYREF( "EdVisualizer", "DebugDrawLabel" ),
                        SW_LOCKEYREF( "EdVisualizer", "DebugDrawTip" ), &DebugDrawVisualizerInternal::gather );

    // 콘솔 명령 — 시나리오 · 콘솔 입력 줄이 부른다(`DevCommandRegistrySubsystem`). 그 기능 옆에 둔다(언리얼 Exec 명령이 그 시스템 파일에 있는 것과 같다).

    SW_DEV_COMMAND( DebugDrawDemo, "debugdraw.demo", "debugdraw.demo [seconds]", "Draw a box, sphere, arrow and text in front of the scene view camera",
                    &DebugDrawVisualizerInternal::runDebugDrawDemo );
} // namespace sw::editor
