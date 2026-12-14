#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/Serialization/Serializer/PropertySerializer.h"

#include "Foundation/Reflection/TypeInfo.h"

#include <charconv>

/**
 * @file SceneInspectDevCommands.cpp
 * @brief 활성 씬을 들여다보고 고치는 개발 명령입니다(`scene.tree` · `object.dump` · `object.place` · `object.active` · `object.destroy`). 상태 해시 명령(`state.*`)은 `SceneObjectHash.cpp` 에 있다.
 */
namespace sw
{
    namespace
    {
        struct SceneInspectCommandsInternal
        {
            static constexpr uint32 kDefaultTreeLimit = 200;

            static DevCommandResult runTree( const SceneIterationKey& key, const vector<string>& listArgument )
            {
                string     reply;
                uint64     limit      = kDefaultTreeLimit;
                const bool bLimitRead = listArgument.empty() || StringUtil::parseUint64( listArgument[0], limit );
                if ( bLimitRead == false )
                    return DevCommandFailure::invalidArguments();
                GameObjectManager* pManager = engine::findActiveObjectManager();
                if ( pManager == nullptr )
                    return DevCommandFailure::make( "no active scene" );
                vector<GameObject*> listObject;
                pManager->getAllGameObjects( key, listObject );
                VectorUtil::sort( listObject, []( const GameObject* pLeft, const GameObject* pRight )
                {
                    return pLeft->getObjectID() < pRight->getObjectID();
                } );
                reply = "objects ";
                StringUtil::appendNumber( reply, listObject.size() );
                reply += '\n';
                uint64 written = 0;
                for ( const GameObject* pObject : listObject )
                {
                    if ( written++ >= limit )
                    {
                        reply += "... (limit reached)\n";
                        break;
                    }
                    StringUtil::appendNumber( reply, pObject->getObjectID() );
                    reply += ' ';
                    reply += pObject->getName().empty() ? "<unnamed>" : pObject->getName().c_str();
                    const GameObject* pParent = pObject->getParent();
                    reply += " parent=";
                    reply += pParent != nullptr && pParent->getName().empty() == false ? pParent->getName().c_str() : "-";
                    reply += pObject->isActive() ? " active=1" : " active=0";
                    reply += " components=";
                    bool bFirst = true;
                    pObject->forEachComponent( [&reply, &bFirst]( Component* pComponent )
                    {
                        const TypeInfo* pType = pComponent->getTypeInfo();
                        if ( bFirst == false )
                            reply += ',';
                        bFirst = false;
                        reply += pType != nullptr ? pType->_name.c_str() : "?";
                    } );
                    reply += '\n';
                }
                return DevCommandReply::ok( reply );
            }

            static DevCommandResult runObjectDump( const vector<string>& listArgument )
            {
                string                      replyText;
                const expected<GameObject*> found = AutomationTarget::findInActiveScene( listArgument[0] );
                if ( found.has_value() == false )
                    return DevCommandFailure::make( toString( found.error() ) );
                const GameObject* const pObject = *found;
                replyText                       = "object ";
                replyText += listArgument[0];
                replyText += " id=";
                StringUtil::appendNumber( replyText, pObject->getObjectID() );
                replyText += pObject->isActive() ? " active=1\n" : " active=0\n";
                const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Snapshot );
                pObject->forEachComponent( [&replyText, &context]( Component* pComponent )
                {
                    const TypeInfo* pType = pComponent->getTypeInfo();
                    if ( pType == nullptr )
                        return;
                    replyText += '[';
                    replyText += pType->_name.c_str();
                    replyText += "]\n";
                    pType->forEachProperty( [&replyText, &context, pComponent]( const PropertyInfo& prop )
                    {
                        replyText += "  ";
                        replyText += prop._name.c_str();
                        replyText += " = ";
                        replyText += PropertySerializer::formatPropertyText( prop, ObjectAddress{ pComponent }, context );
                        replyText += '\n';
                    }, true );
                } );
                return DevCommandReply::ok( replyText );
            }

            /** @brief 활성 씬에서 이름 붙은 오브젝트(`AutomationTarget` 규칙)의 주 씬 컴포넌트입니다. 못 고르거나 씬 컴포넌트가 없으면 그 까닭입니다. */
            static expected<SceneComponent*, DevCommandFailure> findSceneComponent( const string& objectName )
            {
                const expected<GameObject*> found = AutomationTarget::findInActiveScene( objectName );
                if ( found.has_value() == false )
                    return DevCommandFailure::make( toString( found.error() ) );
                SceneComponent* const pScene = ( *found )->getPrimarySceneComponent();
                if ( pScene == nullptr )
                {
                    StringBuilder<constant::buffer::kMax256> reply;
                    reply.appendFormat( "'%#' has no scene component", objectName );
                    return DevCommandFailure::make( reply.view() );
                }
                return pScene;
            }

            /** @brief 이름 붙은 오브젝트의 주 씬 컴포넌트를 로컬 위치 (x, y, z) 에 둡니다(시나리오가 카메라를 멀리 두어 LOD 를 바꾸는 단계). */
            static DevCommandResult setObjectPosition( const vector<string>& listArgument, bool bTeleport )
            {
                float3     position{};
                const bool bParsed = StringUtil::parseFloat( listArgument[1], position._x ) && StringUtil::parseFloat( listArgument[2], position._y ) && StringUtil::parseFloat( listArgument[3], position._z );
                if ( bParsed == false )
                    return DevCommandFailure::invalidArguments();
                const expected<SceneComponent*, DevCommandFailure> scene = findSceneComponent( listArgument[0] );
                if ( scene.has_value() == false )
                    return unexpected<DevCommandFailure>( scene.error() );
                SceneComponent* const                    pScene = *scene;
                StringBuilder<constant::buffer::kMax256> reply;
                // 결정: "그 자리에 멈춰 놓기" 다(언리얼 `SetActorLocation( …, ETeleportType::ResetPhysics )` · 고도 `teleport`) — 순간이동으로 경로를 쓸지 않고,
                // 옮기기 전 운동(내려앉던 캐릭터 · 떨어지던 강체의 속도)을 잇지 않는다. 인자는 로컬 위치라 부모가 있으면 월드로 바꿔 넘긴다.
                const SceneComponent* pParent = pScene->getParent();
                if ( bTeleport )
                    pScene->teleportTo( pParent != nullptr ? float3::transform( position, pParent->getWorldMatrix() ) : position, TeleportType::ResetPhysics );
                else
                    pScene->setLocalPosition( position );
                reply.appendFormat( "%# %#", bTeleport ? "placed" : "moved", listArgument[0] );
                return DevCommandReply::ok( string( reply.view() ) );
            }

            static DevCommandResult runObjectPlace( const vector<string>& listArgument )
            {
                return setObjectPosition( listArgument, true );
            }

            /** @brief 순간이동이 아니라 움직인 것으로 옮깁니다 — 지난 자리를 든 것(끌린 자국 · 궤적)이 두 자리 사이를 잇는다. */
            static DevCommandResult runObjectMove( const vector<string>& listArgument )
            {
                return setObjectPosition( listArgument, false );
            }

            /** @brief 이름 붙은 오브젝트의 주 씬 컴포넌트를 로컬 요 @p 도만큼 한 프레임에 돌립니다(시나리오가 빠른 회전 뒤 스프링 머리카락 · 망토를 본다). */
            static DevCommandResult runObjectTurn( const vector<string>& listArgument )
            {
                float32 degrees = 0.0f;
                if ( StringUtil::parseFloat( listArgument[1], degrees ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<SceneComponent*, DevCommandFailure> scene = findSceneComponent( listArgument[0] );
                if ( scene.has_value() == false )
                    return unexpected<DevCommandFailure>( scene.error() );
                SceneComponent* const                    pScene = *scene;
                StringBuilder<constant::buffer::kMax256> reply;
                float3                                   rotation = pScene->getLocalRotation();
                rotation._y += degrees * MathUtil::kDegreeToRadian;
                pScene->setLocalRotation( rotation );
                reply.appendFormat( "turned %#", listArgument[0] );
                return DevCommandReply::ok( string( reply.view() ) );
            }

            /** @brief 이름 붙은 오브젝트를 켜고 끕니다(`GameObject::setActive` — 시나리오가 트리거 · 지역 안에서 끈 대상의 이탈, 다시 켠 대상의 진입을 본다). */
            static DevCommandResult runObjectActive( const vector<string>& listArgument )
            {
                const bool bParsed = listArgument[1] == "0" || listArgument[1] == "1";
                if ( bParsed == false )
                    return DevCommandFailure::invalidArguments();
                const expected<GameObject*> found = AutomationTarget::findInActiveScene( listArgument[0] );
                if ( found.has_value() == false )
                    return DevCommandFailure::make( toString( found.error() ) );
                StringBuilder<constant::buffer::kMax256> reply;
                ( *found )->setActive( listArgument[1] == "1" );
                reply.appendFormat( "%#%#", listArgument[1] == "1" ? "activated " : "deactivated ", listArgument[0] );
                return DevCommandReply::ok( string( reply.view() ) );
            }

            /** @brief 이름 붙은 오브젝트를 지웁니다. 시나리오가 트리거 · 지역 안에서 지운 대상의 이탈(로그아웃 · 죽음)을 본다. */
            static DevCommandResult runObjectDestroy( const vector<string>& listArgument )
            {
                const expected<GameObject*> found = AutomationTarget::findInActiveScene( listArgument[0] );
                if ( found.has_value() == false )
                    return DevCommandFailure::make( toString( found.error() ) );
                GameObject* const                        pObject  = *found;
                GameObjectManager* const                 pManager = pObject->getMutableManager();
                StringBuilder<constant::buffer::kMax256> reply;
                if ( pManager == nullptr )
                {
                    reply.appendFormat( "'%#' has no manager", listArgument[0] );
                    return DevCommandFailure::make( reply.view() );
                }
                pManager->destroyGameObject( pObject );
                reply.appendFormat( "destroyed %#", listArgument[0] );
                return DevCommandReply::ok( string( reply.view() ) );
            }
        };
    } // namespace

    SW_DEV_SCENE_COMMAND( SceneTree, "scene.tree", "scene.tree [limit]", "List the objects of the active scene (id, name, parent, active, components)", &SceneInspectCommandsInternal::runTree );
    SW_DEV_COMMAND( ObjectDump, "object.dump", "object.dump <name>", "Print the components and property values of a named object of the active scene",
                    &SceneInspectCommandsInternal::runObjectDump );
    SW_DEV_COMMAND( ObjectPlace, "object.place", "object.place <name> <x> <y> <z>", "Teleport a named object of the active scene to a local position and stop its motion (scenarios move the camera to change LOD)",
                    &SceneInspectCommandsInternal::runObjectPlace );
    SW_DEV_COMMAND( ObjectMove, "object.move", "object.move <name> <x> <y> <z>", "Move a named object of the active scene to a local position as ordinary motion, not a teleport (trail and drag checks)",
                    &SceneInspectCommandsInternal::runObjectMove );
    SW_DEV_COMMAND( ObjectTurn, "object.turn", "object.turn <name> <yaw degrees>", "Turn a named object of the active scene about its local up axis in one frame (spring hair and cloth checks)",
                    &SceneInspectCommandsInternal::runObjectTurn );
    SW_DEV_COMMAND( ObjectActive, "object.active", "object.active <name> <0|1>", "Deactivate or activate a named object of the active scene (trigger and zone exit and enter checks)",
                    &SceneInspectCommandsInternal::runObjectActive );
    SW_DEV_COMMAND( ObjectDestroy, "object.destroy", "object.destroy <name>", "Destroy a named object of the active scene (trigger and zone exit checks - logout, death)",
                    &SceneInspectCommandsInternal::runObjectDestroy );
} // namespace sw
