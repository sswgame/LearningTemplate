/**
 * @file SceneMeasureDevCommands.cpp
 * @brief 씬 안의 거리 · 각 재기(`debug.measure`), 대상 보기 카메라(`debug.goto` 와 HUD 섹션 `debugcamera` 의 숫자패드 조작), 화면 가운데 · 마우스 자리 오브젝트 고르기(`debug.pick` 과 HUD 섹션 `pick` 의 왼쪽 단추), 대상만 보기 · 숨기기(`debug.isolate` · `debug.hide`)입니다.
 */
#include "pch.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Ray.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/Duration.h"

#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/System/Console/DebugHUDSectionWriter.inl"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"
#include "Dev/Engine/System/Console/GameplayDebugTarget.h"
#include "Dev/Engine/World/Scene/DevSceneIterationAccess.h"
#include "Dev/Tools/Commands/SceneMeasure.h"
#include "Dev/Tools/Console/DebugHUDSectionLines.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/Platform/Input/Device/MouseDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Rendering/Graphics/DebugDraw/IDebugDrawQueue.h"
#include "Engine/Rendering/Graphics/View/SceneViewQuery.h"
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
            static constexpr int32       kPickSectionOrder   = 224; ///< 대상을 보이는 `labels` 바로 앞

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
                const InputSubsystem* const         pInput          = engine::EngineScopeUtil::findSubsystem<InputSubsystem>();
                const GameTimeScaleSubsystem* const pTimeScale      = engine::EngineScopeUtil::findSubsystem<GameTimeScaleSubsystem>();
                const bool                          bMissingService = pInput == nullptr || pTimeScale == nullptr;
                if ( pCamera == nullptr || bMissingService )
                    return;
                const float32 seconds = pTimeScale->getUnscaledDeltaTime().count();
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
                    return unexpected( Error{ Error::Type::NotFound, "object has no scene component", argument } );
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
                DevCommandReply        reply        = DevCommandReply::okFormat( "distance %.2f horizontal %.2f heading %.1f pitch %.1f", measure._distance,
                                                                                 measure._horizontalDistance, measure._headingDegrees, measure._pitchDegrees );
                IDebugDrawQueue* const pQueue       = engine::EngineScopeUtil::findSubsystem<IDebugDrawQueue>();
                if ( pQueue != nullptr )
                {
                    const float4   color{ kLineRed, 1.0f, 1.0f, 1.0f };
                    const Duration duration = Duration::fromSeconds( kDrawSeconds );
                    pQueue->drawLine( fromPosition, toPosition, color, duration, {} );
                    fixed_string<constant::buffer::kMax32> label;
                    formatstring( label, "%.2f m", measure._distance );
                    pQueue->drawText( ( fromPosition + toPosition ) * 0.5f, label.view(), color, duration, {} );
                }
                SW_LOG_INFO_ID( "DebugMeasure.Result", "distance %.2f horizontal %.2f heading %.1f pitch %.1f", measure._distance, measure._horizontalDistance,
                                measure._headingDegrees, measure._pitchDegrees );
                return reply;
            }

            /** @brief 마우스 자리를 지나는 광선의 방향입니다. 게임 화면이 없거나 마우스가 그 밖이면 비어 있습니다. */
            static optional<float3> findCursorDirection( const CameraComponent& camera )
            {
                const InputSubsystem* const pInput = engine::EngineScopeUtil::findSubsystem<InputSubsystem>();
                if ( pInput == nullptr || pInput->getGameViewRect().isEmpty() )
                    return nullopt;
                const float2 cursor   = pInput->getMousePositionNormalized();
                const bool   bInsideX = 0.0f <= cursor._x && cursor._x <= 1.0f;
                const bool   bInsideY = 0.0f <= cursor._y && cursor._y <= 1.0f;
                if ( bInsideX == false || bInsideY == false )
                    return nullopt;
                const float32        aspect = static_cast<float32>( pInput->getGameViewRect()._size._x ) / static_cast<float32>( pInput->getGameViewRect()._size._y );
                const SceneViewQuery query  = SceneViewQuery::make( camera.getViewProjectionMatrix( aspect ), camera.getCameraPosition() );
                Ray                  ray;
                if ( query.screenToWorldRay( cursor, float2{ 1.0f, 1.0f }, ray ) == false )
                    return nullopt;
                return ray._direction;
            }

            static DevCommandResult runPick( const SceneIterationKey& key, const vector<string>& listArgument )
            {
                if ( listArgument.empty() == false && listArgument[0] != "cursor" )
                    return DevCommandFailure::invalidArguments();
                return pickTarget( key, listArgument.empty() == false );
            }

            static void writePick( DebugHUDSectionWriter& writer ) { writer.addLine( "click", "left mouse button picks the debug target" ); }

            /** @brief 섹션이 켜진 동안 왼쪽 단추를 누른 프레임에 마우스 자리 오브젝트를 고릅니다. 게임도 그 누름을 받는다 — 그래서 `labels` 와 따로 켠다. */
            static void pickOnClick( const DebugHUDSectionDraw& /*draw*/ )
            {
                const InputSubsystem* const pInput = engine::EngineScopeUtil::findSubsystem<InputSubsystem>();
                const MouseDevice* const    pMouse = pInput != nullptr ? pInput->getMouse() : nullptr;
                if ( pMouse != nullptr && pMouse->wasButtonPressed( MouseButton::Left ) )
                    (void)pickTarget( DevSceneIterationAccess::getKey(), true ); // 가까운 것이 없으면 앞 대상을 그대로 둔다
            }

            /** @brief 지금 게임 카메라가 보는 방향(@p bCursor 면 마우스 자리)에 가장 가까운 오브젝트를 디버그 대상으로 잡습니다. */
            static DevCommandResult pickTarget( const SceneIterationKey& key, bool bCursor )
            {
                const GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                    return DevCommandFailure::noActiveScene();
                const CameraComponent* pCamera = pManager->getCameraRegistry().getCutCamera();
                if ( pCamera == nullptr )
                    pCamera = pManager->getCameraRegistry().selectCamera( CameraRole::Game );
                if ( pCamera == nullptr )
                    return DevCommandFailure::make( "debug.pick: no game camera" );

                const float3 eye     = pCamera->getCameraPosition();
                float3       forward = pCamera->getCameraForward();
                if ( bCursor )
                {
                    const optional<float3> cursor = findCursorDirection( *pCamera );
                    if ( cursor.has_value() == false )
                        return DevCommandFailure::make( "debug.pick: [cursor] needs the mouse over a game view" );
                    forward = *cursor;
                }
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

            /** @brief 그리기에서 빼고 적어 둡니다. 다른 규칙(시야 · 사진 모드)이 이미 숨긴 것은 적지 않아 되돌릴 때 건드리지 않습니다. */
            static void hide( GameObject& object )
            {
                if ( object.isRenderHidden() )
                    return;
                object.setRenderHidden( true );
                engine::EngineScopeUtil::getSubsystem<DebugHUDRegistrySubsystem>().addRenderHidden( object.getHandle() );
            }

            static void showAll( GameObjectManager& manager )
            {
                for ( const GameObjectHandle& handle : engine::EngineScopeUtil::getSubsystem<DebugHUDRegistrySubsystem>().takeRenderHidden() )
                {
                    GameObject* const pObject = manager.resolveGameObject( handle );
                    if ( pObject != nullptr )
                        pObject->setRenderHidden( false );
                }
            }

            /** @brief `debug.hide <오브젝트>` 는 그 오브젝트를 그리지 않고, `debug.hide off` 는 뺀 것을 모두 다시 그립니다. 게임 판정은 그대로입니다. */
            static DevCommandResult runHide( const vector<string>& listArgument )
            {
                GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                    return DevCommandFailure::noActiveScene();
                if ( listArgument[0] == "off" )
                {
                    showAll( *pManager );
                    return DevCommandReply::ok( "debug.hide: off" );
                }
                const expected<const SceneComponent*> root = findRoot( *pManager, listArgument[0] );
                if ( root.has_value() == false )
                    return DevCommandFailure::make( root.error() );
                GameObject* const pObject = pManager->resolveGameObject( ( *root )->getOwner().getHandle() );
                if ( pObject != nullptr )
                    hide( *pObject );
                return DevCommandReply::okFormat( "debug.hide: %#", ( *root )->getOwner().getName().c_str() );
            }

            /** @brief `debug.isolate <오브젝트>` 는 그 오브젝트만 그리고, `debug.isolate off` 는 되돌립니다(언리얼 `Isolate Selected`). */
            static DevCommandResult runIsolate( const SceneIterationKey& key, const vector<string>& listArgument )
            {
                GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                    return DevCommandFailure::noActiveScene();
                showAll( *pManager );
                if ( listArgument[0] == "off" )
                    return DevCommandReply::ok( "debug.isolate: off" );
                const expected<const SceneComponent*> root = findRoot( *pManager, listArgument[0] );
                if ( root.has_value() == false )
                    return DevCommandFailure::make( root.error() );
                const uint64             keptID = ( *root )->getOwner().getObjectID();
                vector<GameObjectHandle> listOther;
                pManager->forEachGameObject( key, [&listOther, keptID]( const GameObject* pObject )
                {
                    if ( pObject != nullptr && pObject->getObjectID() != keptID )
                        listOther.push_back( pObject->getHandle() );
                } );
                for ( const GameObjectHandle& handle : listOther )
                {
                    GameObject* const pObject = pManager->resolveGameObject( handle );
                    if ( pObject != nullptr )
                        hide( *pObject );
                }
                return DevCommandReply::okFormat( "debug.isolate: %#", ( *root )->getOwner().getName().c_str() );
            }

            /** @brief `debug.select <섹션> <줄 이름>` — 개발 창에서 줄을 누른 것과 같다: 그 줄의 오브젝트를 대상으로 잡고 디버그 카메라를 옮깁니다. */
            static DevCommandResult runSelect( const SceneIterationKey& key, const vector<string>& listArgument )
            {
                const DebugHUDRegistrySubsystem* const   pRegistry = engine::EngineScopeUtil::findSubsystem<DebugHUDRegistrySubsystem>();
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
                return runGoto( vector<string>{ argument.toString() } );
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
    SW_DEV_SCENE_COMMAND( DebugPick, "debug.pick", "debug.pick [cursor]", "Make the object nearest to the view center (or the mouse) the debug target",
                          &SceneMeasureDevCommandsInternal::runPick );
    SW_DEV_COMMAND( DebugHide, "debug.hide", "debug.hide <object|#id|off>", "Stop drawing an object (off draws everything again)", &SceneMeasureDevCommandsInternal::runHide );
    SW_DEV_SCENE_COMMAND( DebugIsolate, "debug.isolate", "debug.isolate <object|#id|off>", "Draw only one object", &SceneMeasureDevCommandsInternal::runIsolate );
    SW_DEV_SCENE_COMMAND( DebugSelect, "debug.select", "debug.select <section> <line>", "Target the object of a debug HUD line and look at it with the debug camera",
                          &SceneMeasureDevCommandsInternal::runSelect );
    SW_DEBUG_HUD_CATEGORY( debugcamera, "debugcamera", "Debug camera (numpad fly)", SceneMeasureDevCommandsInternal::kCameraSectionOrder, DebugHUDSectionFlag::DrawsWhileHidden,
                           &SceneMeasureDevCommandsInternal::writeCamera, &SceneMeasureDevCommandsInternal::flyCamera, nullptr );
    SW_DEBUG_HUD_CATEGORY( pick, "pick", "Click to pick the debug target", SceneMeasureDevCommandsInternal::kPickSectionOrder, DebugHUDSectionFlag::None, &SceneMeasureDevCommandsInternal::writePick,
                           &SceneMeasureDevCommandsInternal::pickOnClick, nullptr );
} // namespace sw
