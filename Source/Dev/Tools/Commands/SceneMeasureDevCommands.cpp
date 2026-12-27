/**
 * @file SceneMeasureDevCommands.cpp
 * @brief 씬 안의 거리 · 각 재기(`debug.measure`), 대상 보기 카메라(`debug.goto` 와 HUD 섹션 `debugcamera` 의 숫자패드 조작), 화면 가운데 오브젝트 고르기(`debug.pick`)입니다.
 */
#include "pch.h"

#include "Core/Base/Duration.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/System/Console/DebugHUDSectionFormat.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"
#include "Dev/Engine/System/Console/GameplayDebugTarget.h"
#include "Dev/Tools/Commands/SceneMeasure.h"
#include "Dev/Tools/Console/DebugHUDSectionLines.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Rendering/Graphics/DebugDraw/IDebugDrawQueue.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw
{
    namespace
    {
        struct SceneMeasureDevCommandsInternal
        {
            static constexpr const utf8* kCameraName         = "DebugCamera";
            static constexpr float32     kGotoHeight         = 3.0f; ///< 대상 위로 올린 높이(m)
            static constexpr float32     kGotoDistance       = 6.0f; ///< 대상에서 -Z 로 물러선 거리(m)
            static constexpr int32       kDrawSeconds        = 10;
            static constexpr float32     kMaxPickDegrees     = 15.0f; ///< 화면 가운데에서 이 각 안의 오브젝트만 고른다
            static constexpr float32     kLineRed            = 0.2f;  ///< 청록 선의 빨강 성분
            static constexpr float32     kFlySpeed           = 8.0f;  ///< 디버그 카메라 이동(m/s)
            static constexpr float32     kTurnSpeed          = 1.5f;  ///< 디버그 카메라 요 회전(rad/s)
            static constexpr int32       kCameraSectionOrder = 47;

            static CameraComponent* findDebugCamera( const GameObjectManager& manager )
            {
                const GameObject* const pObject = manager.findGameObjectByName( hashed_string( kCameraName ) );
                return pObject != nullptr ? pObject->getComponent<CameraComponent>() : nullptr;
            }

            /** @brief 누른 키 쌍의 방향입니다(-1 · 0 · 1). */
            static float32 readAxis( const InputSubsystem& input, Key positive, Key negative )
            {
                return ( input.isKeyDown( positive ) ? 1.0f : 0.0f ) - ( input.isKeyDown( negative ) ? 1.0f : 0.0f );
            }

            static void writeCamera( DebugHUDSectionWriter& writer )
            {
                const GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                const CameraComponent* const   pCamera  = pManager != nullptr ? findDebugCamera( *pManager ) : nullptr;
                if ( pCamera == nullptr )
                {
                    writer.addLine( "camera", "off (debug.goto <object>)" );
                    return;
                }
                const float3 position = pCamera->getWorldPosition();
                writer.addLineFormat( "position", "%.2f %.2f %.2f", position._x, position._y, position._z );
                writer.addLine( "keys", "numpad 8/2 4/6 move, 9/3 up/down, 7/1 turn" );
            }

            /** @brief 디버그 카메라가 있으면 숫자패드로 옮깁니다. 게임 시간 배율 · 일시정지와 상관없이 실제 프레임 시간을 씁니다. */
            static void flyCamera( const DebugHUDSectionDraw& /*draw*/ )
            {
                const GameObjectManager* const      pManager        = engine::ActiveSceneUtil::findActiveObjectManager();
                CameraComponent* const              pCamera         = pManager != nullptr ? findDebugCamera( *pManager ) : nullptr;
                const InputSubsystem* const         pInput          = engine::findSubsystem<InputSubsystem>();
                const GameTimeScaleSubsystem* const pTimeScale      = engine::findSubsystem<GameTimeScaleSubsystem>();
                const bool                          bMissingService = pInput == nullptr || pTimeScale == nullptr;
                if ( pCamera == nullptr || bMissingService )
                    return;
                const float32 seconds = static_cast<float32>( pTimeScale->getUnscaledDeltaTime().count() );
                const float32 turn    = readAxis( *pInput, Key::Numpad1, Key::Numpad7 );
                if ( turn != 0.0f )
                {
                    float3 rotation = pCamera->getLocalRotation();
                    rotation._y += turn * kTurnSpeed * seconds; // 7 은 왼쪽(요 감소), 1 은 오른쪽
                    pCamera->setLocalRotation( rotation );
                }
                const float3 axis{ readAxis( *pInput, Key::Numpad6, Key::Numpad4 ), readAxis( *pInput, Key::Numpad9, Key::Numpad3 ), readAxis( *pInput, Key::Numpad8, Key::Numpad2 ) };
                if ( axis.getLengthSquared() > 0.0f )
                    pCamera->setWorldPosition( pCamera->getWorldPosition() + SceneMeasure::computeFreeMove( pCamera->getCameraForward(), axis, kFlySpeed * seconds ) );
            }

            static expected<const SceneComponent*> findRoot( const GameObjectManager& manager, const string& argument )
            {
                const expected<GameObjectHandle> handle = GameplayDebugTarget::resolveTargetArgument( manager, argument );
                if ( handle.has_value() == false )
                    return unexpected( handle.error() );
                const GameObject* const     pObject = manager.resolveGameObject( *handle );
                const SceneComponent* const pRoot   = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
                if ( pRoot == nullptr )
                    return unexpected( Error{ ErrorKind::NotFound, "object has no scene component", argument } );
                return pRoot;
            }

            static DevCommandResult runMeasure( const vector<string>& listArgument )
            {
                const GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                    return DevCommandFailure::noActiveScene();
                const expected<const SceneComponent*> from = findRoot( *pManager, listArgument[0] );
                if ( from.has_value() == false )
                    return DevCommandFailure::make( from.error() );
                const expected<const SceneComponent*> to = findRoot( *pManager, listArgument[1] );
                if ( to.has_value() == false )
                    return DevCommandFailure::make( to.error() );

                const float3           fromPosition = ( *from )->getWorldPosition();
                const float3           toPosition   = ( *to )->getWorldPosition();
                const SceneMeasure     measure      = SceneMeasure::between( fromPosition, toPosition );
                const DevCommandReply  reply        = DevCommandReply::okFormat( "distance %.2f horizontal %.2f heading %.1f pitch %.1f", measure._distance,
                                                                                 measure._horizontalDistance, measure._headingDegrees, measure._pitchDegrees );
                IDebugDrawQueue* const pQueue       = engine::findSubsystem<IDebugDrawQueue>();
                if ( pQueue != nullptr )
                {
                    const float4   color{ kLineRed, 1.0f, 1.0f, 1.0f };
                    const Duration duration = Duration::fromSeconds( kDrawSeconds );
                    pQueue->drawLine( fromPosition, toPosition, color, duration );
                    fixed_string<constant::buffer::kMax32> label;
                    formatstring( label, "%.2f m", measure._distance );
                    pQueue->drawText( ( fromPosition + toPosition ) * 0.5f, label.view(), color, duration );
                }
                SW_LOG_INFO_ID( "DebugMeasure.Result", "distance %.2f horizontal %.2f heading %.1f pitch %.1f", measure._distance, measure._horizontalDistance,
                                measure._headingDegrees, measure._pitchDegrees );
                return reply;
            }

            /** @brief 지금 게임 카메라가 보는 방향에 가장 가까운 오브젝트를 디버그 대상으로 잡습니다(게임 화면에서 누르는 고르기 자리). */
            static DevCommandResult runPick( const SceneIterationKey& key, const vector<string>& /*listArgument*/ )
            {
                const GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                    return DevCommandFailure::noActiveScene();
                const CameraComponent* pCamera = pManager->getCameraRegistry().getCutCamera();
                if ( pCamera == nullptr )
                    pCamera = pManager->getCameraRegistry().selectCamera( CameraRole::Game );
                if ( pCamera == nullptr )
                    return DevCommandFailure::make( "debug.pick: no game camera" );

                const float3      eye       = pCamera->getCameraPosition();
                const float3      forward   = pCamera->getCameraForward();
                const GameObject* pBest     = nullptr;
                float32           bestAngle = kMaxPickDegrees;
                pManager->forEachGameObject( key, [&]( const GameObject* pObject )
                {
                    if ( pObject == nullptr || pObject == &pCamera->getOwner() )
                        return;
                    const SceneComponent* const pRoot = pObject->getPrimarySceneComponent();
                    if ( pRoot == nullptr )
                        return;
                    const float32 angle = SceneMeasure::computeViewAngleDegrees( eye, forward, pRoot->getWorldPosition() );
                    // 순회 차례는 실행마다 다르다 — 각이 같으면 오브젝트 번호가 작은 것
                    const bool bCloser = angle < bestAngle || ( angle == bestAngle && pBest != nullptr && pObject->getObjectID() < pBest->getObjectID() );
                    if ( bCloser == false )
                        return;
                    bestAngle = angle;
                    pBest     = pObject;
                } );
                if ( pBest == nullptr )
                    return DevCommandFailure::make( "debug.pick: nothing near the view center" );
                GameplayDebugTarget::setTarget( pBest->getHandle() );
                SW_LOG_INFO_ID( "DebugPick.Result", "debug.pick: %# #%#", pBest->getName().c_str(), pBest->getObjectID() );
                return DevCommandReply::okFormat( "debug.pick: %# #%#", pBest->getName().c_str(), pBest->getObjectID() );
            }

            /** @brief `debug.select <섹션> <줄 이름>` — 개발 창에서 줄을 누른 것과 같다: 그 줄의 오브젝트를 대상으로 잡고 디버그 카메라를 옮깁니다. */
            static DevCommandResult runSelect( const SceneIterationKey& key, const vector<string>& listArgument )
            {
                const DebugHUDRegistrySubsystem* const   pRegistry = engine::findSubsystem<DebugHUDRegistrySubsystem>();
                const DebugHUDSectionRegistration* const pSection  = pRegistry != nullptr ? pRegistry->findSection( listArgument[0] ) : nullptr;
                if ( pSection == nullptr )
                    return DevCommandFailure::makeFormat( "debug.select: no section '%#' (hud list)", listArgument[0] );
                DebugHUDSectionWriter writer{ key };
                writer.showAllLines();
                DebugHUDSectionLines::write( *pSection, writer );
                const GameObjectHandle object = DebugHUDSectionLines::findLineObject( writer, listArgument[1] );
                if ( object.isValid() == false )
                    return DevCommandFailure::makeFormat( "debug.select: no object line '%#' in '%#'", listArgument[1], listArgument[0] );
                GameplayDebugTarget::setTarget( object );
                fixed_string<constant::buffer::kMax32> argument;
                formatstring( argument, "#%#", object.objectID() );
                return runGoto( vector<string>{ string( argument.view() ) } );
            }

            /**
             * @brief `debug.goto <오브젝트>` 는 디버그 카메라를 그 오브젝트 뒤 위에 세워 보게 하고, `debug.goto off` 는 지웁니다. 게임은 멈추지 않습니다.
             * @details 우선순위가 가장 높은 게임 카메라라 고르기에서 이긴다. shortcut: 컷 카메라(시네마틱)가 있으면 그것이 그린다 — 컷 중에도 보려면 `setCutCamera` 자리를 쥔다.
             */
            static DevCommandResult runGoto( const vector<string>& listArgument )
            {
                GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                    return DevCommandFailure::noActiveScene();
                const hashed_string cameraName( kCameraName );
                if ( listArgument[0] == "off" )
                {
                    pManager->destroyGameObject( pManager->findGameObjectByName( cameraName ) );
                    return DevCommandReply::ok( "debug.goto: off" );
                }
                const expected<const SceneComponent*> root = findRoot( *pManager, listArgument[0] );
                if ( root.has_value() == false )
                    return DevCommandFailure::make( root.error() );
                const float3           target  = ( *root )->getWorldPosition();
                const float3           eye     = target + float3( 0.0f, kGotoHeight, -kGotoDistance );
                CameraComponent* const pCamera = CameraComponent::getOrCreateNamed( pManager, cameraName, CameraRole::Game, eye, target );
                if ( pCamera == nullptr )
                    return DevCommandFailure::make( "debug.goto: could not create the debug camera" );
                pCamera->setPriority( MathUtil::kMaxInt32 );
                pCamera->getOwner().setTransient( true );
                SW_LOG_INFO_ID( "DebugGoto.Result", "debug.goto: %#", ( *root )->getOwner().getName().c_str() );
                return DevCommandReply::okFormat( "debug.goto: %#", ( *root )->getOwner().getName().c_str() );
            }
        };
    } // namespace

    SW_DEV_COMMAND( DebugMeasure, "debug.measure", "debug.measure <object|#id> <object|#id>", "Distance, heading and pitch between two objects (draws a line)",
                    &SceneMeasureDevCommandsInternal::runMeasure );
    SW_DEV_COMMAND( DebugGoto, "debug.goto", "debug.goto <object|#id|off>", "Look at an object with a debug camera while the game keeps running", &SceneMeasureDevCommandsInternal::runGoto );
    SW_DEV_SCENE_COMMAND( DebugPick, "debug.pick", "debug.pick", "Make the object nearest to the view center the debug target", &SceneMeasureDevCommandsInternal::runPick );
    SW_DEV_SCENE_COMMAND( DebugSelect, "debug.select", "debug.select <section> <line>", "Target the object of a debug HUD line and look at it with the debug camera",
                          &SceneMeasureDevCommandsInternal::runSelect );
    SW_DEBUG_HUD_CATEGORY( debugcamera, "debugcamera", "Debug camera (numpad fly)", SceneMeasureDevCommandsInternal::kCameraSectionOrder, DebugHUDSectionFlag::kDrawsWhileHidden,
                           &SceneMeasureDevCommandsInternal::writeCamera, &SceneMeasureDevCommandsInternal::flyCamera, nullptr );
} // namespace sw
