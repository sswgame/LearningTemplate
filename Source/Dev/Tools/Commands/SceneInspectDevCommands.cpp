#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Automation/Interface/AutomationComponentWatch.h"
#include "Dev/Tools/Automation/Interface/AutomationWatchRegistry.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Console/SceneTreeRow.h"
#include "Dev/Tools/World/Interface/DevStateText.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/World/Destruction/DestructionDamageEvent.h"
#include "Engine/World/Destruction/FractureBaseComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/TypeInfo.h"

/**
 * @file SceneInspectDevCommands.cpp
 * @brief 활성 씬을 들여다보고 고치는 개발 명령입니다(`scene.tree` · `object.dump` · `object.place` · `object.active` · `object.damage` · `object.destroy`). 상태 해시 명령(`state.*`)은 `StateHashDevCommands.cpp` 에 있다.
 */
namespace sw
{
    namespace
    {
        struct SceneInspectDevCommandsInternal
        {
            static constexpr uint32 kDefaultTreeLimit = 200;

            static DevCommandResult runTree( const SceneIterationKey& key, const vector<string>& listArgument )
            {
                string     reply;
                uint64     limit      = kDefaultTreeLimit;
                const bool bLimitRead = listArgument.empty() || StringUtil::parseUint64( listArgument[0], limit );
                if ( bLimitRead == false )
                    return DevCommandFailure::invalidArguments();
                GameObjectManager* pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                    return DevCommandFailure::noActiveScene();
                vector<GameObject*> listObject;
                pManager->getAllGameObjects( key, listObject );
                VectorUtil::sort( listObject, []( const GameObject* pLeft, const GameObject* pRight )
                {
                    return pLeft->getObjectID() < pRight->getObjectID();
                } );
                // 줄 형식은 읽는 쪽(에디터 원격 검사기)과 함께 `SceneTreeRow` 하나가 정한다.
                SceneTreeRow::appendHead( reply, listObject.size() );
                uint64 written = 0;
                for ( const GameObject* pObject : listObject )
                {
                    if ( written++ >= limit )
                    {
                        SceneTreeRow::appendLimitReached( reply );
                        break;
                    }
                    SceneTreeRow      row;
                    const GameObject* pParent = pObject->getParent();
                    row._objectID             = pObject->getObjectID();
                    row._name                 = pObject->getName().c_str();
                    row._parentName           = pParent != nullptr ? pParent->getName().c_str() : "";
                    row._bActive              = pObject->isActiveSelf();
                    pObject->forEachComponent( [&row]( Component* pComponent )
                    {
                        const TypeInfo* pType = pComponent->getTypeInfo();
                        if ( row._components.empty() == false )
                            row._components += ',';
                        row._components += pType != nullptr ? pType->_name.c_str() : "?";
                    } );
                    row.appendLine( reply );
                }
                return DevCommandReply::ok( reply );
            }

            static DevCommandResult runObjectDump( const vector<string>& listArgument )
            {
                const expected<GameObject*> found = AutomationTarget::findInActiveScene( listArgument[0] );
                if ( found.has_value() == false )
                    return DevCommandFailure::make( found.error() );
                const GameObject* const pObject = *found;
                DevCommandReply         reply   = DevCommandReply::ok();
                reply.appendFormat( "object %# id=%#%#", listArgument[0], pObject->getObjectID(), pObject->isActiveSelf() ? " active=1\n" : " active=0\n" );
                const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Snapshot );
                pObject->forEachComponent( [&reply, &context]( Component* pComponent )
                {
                    const TypeInfo* pType = pComponent->getTypeInfo();
                    if ( pType == nullptr )
                        return;
                    reply.appendFormat( "[%#]\n", pType->_name.c_str() );
                    pType->forEachProperty( [&reply, &context, pComponent]( const PropertyInfo& prop )
                    {
                        reply.appendFormat( "  %# = %#\n", prop._name.c_str(), PropertySerializer::formatPropertyText( prop, ObjectAddress{ pComponent }, context ) );
                    } );
                    // 손으로 싣는 값 · 저장하지 않는 값(개발 구성 칸)은 위 목록에 없다.
                    vector<const PropertyInfo*> listDevProperty;
                    DevStateText::collectProperties( *pType, listDevProperty );
                    for ( const PropertyInfo* pProp : listDevProperty )
                    {
                        reply.appendFormat( "  %# = %#\n", pProp->_name.c_str(), DevStateText::formatProperty( *pProp, pComponent ) );
                    }
                } );
                return reply;
            }

            /** @brief 활성 씬에서 이름 붙은 오브젝트(`AutomationTarget` 규칙)의 첫 씬 컴포넌트입니다. 못 고르거나 씬 컴포넌트가 없으면 그 까닭입니다. */
            static expected<SceneComponent*, DevCommandFailure> findSceneComponent( const string& objectName )
            {
                const expected<SceneComponent*> found = AutomationTarget::findComponentInActiveScene<SceneComponent>( objectName );
                if ( found.has_value() == false )
                    return DevCommandFailure::make( found.error() );
                return *found;
            }

            /**
             * @brief `<name> <x> <y> <z>` 의 오브젝트를 그 자리로 옮깁니다. 넷(teleport · move · object.place · object.move)이 좌표 공간과 옮기는 방식만 달리 이것을 부른다.
             * @param bLocal 참이면 인자는 부모 기준 자리다(부모가 없으면 월드).
             * @param teleport 있으면 그 종류로 순간이동한다(경로를 쓸지 않는다). 없으면 이어진 움직임이라 지난 자리를 든 것(끌린 자국 · 궤적 · 화면 속도)이 두 자리 사이를 잇는다.
             */
            static DevCommandResult placeObject( const vector<string>& listArgument, const bool bLocal, const optional<TeleportType>& teleport, const utf8* pVerb )
            {
                float3 position{};
                if ( DevCommandRegistrySubsystem::readFloat3Argument( listArgument, 1, position ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<SceneComponent*, DevCommandFailure> scene = findSceneComponent( listArgument[0] );
                if ( scene.has_value() == false )
                    return DevCommandFailure::make( scene.error() );
                SceneComponent* const pScene  = *scene;
                const SceneComponent* pParent = bLocal ? pScene->getParent() : nullptr;
                if ( teleport.has_value() )
                    pScene->teleportTo( pParent != nullptr ? float3::transform( position, pParent->getWorldMatrix() ) : position, *teleport );
                else if ( bLocal )
                    pScene->setLocalPosition( position );
                else
                    pScene->setWorldPosition( position );
                return DevCommandReply::okFormat( "%# %#", pVerb, listArgument[0] );
            }

            /** @brief `teleport` — 월드 자리로 순간이동합니다. 속도는 잇는다(`TeleportType::TeleportPhysics`). */
            static DevCommandResult runTeleport( const vector<string>& listArgument )
            {
                return placeObject( listArgument, false, TeleportType::TeleportPhysics, "teleported" );
            }

            /** @brief `move` — 월드 자리로 이어진 움직임으로 옮깁니다(시나리오가 이어진 카메라 움직임을 만든다). */
            static DevCommandResult runMove( const vector<string>& listArgument )
            {
                return placeObject( listArgument, false, nullopt, "moved" );
            }

            /**
             * @brief `object.place` — 로컬 자리에 "그 자리에 멈춰 놓기" 입니다(언리얼 `SetActorLocation( …, ETeleportType::ResetPhysics )` · 고도 `teleport`).
             *        옮기기 전 운동(내려앉던 캐릭터 · 떨어지던 강체의 속도)을 잇지 않는다(시나리오가 카메라를 멀리 두어 LOD 를 바꾸는 단계).
             */
            static DevCommandResult runObjectPlace( const vector<string>& listArgument )
            {
                return placeObject( listArgument, true, TeleportType::ResetPhysics, "placed" );
            }

            /** @brief `object.move` — 로컬 자리로 이어진 움직임으로 옮깁니다. */
            static DevCommandResult runObjectMove( const vector<string>& listArgument )
            {
                return placeObject( listArgument, true, nullopt, "moved" );
            }

            /** @brief 이름 붙은 오브젝트의 주 씬 컴포넌트를 로컬 요 @p 도만큼 한 프레임에 돌립니다(시나리오가 빠른 회전 뒤 스프링 머리카락 · 망토를 본다). */
            static DevCommandResult runObjectTurn( const vector<string>& listArgument )
            {
                float32 degrees = 0.0f;
                if ( StringUtil::parseFloat( listArgument[1], degrees ) == false )
                    return DevCommandFailure::invalidArguments();
                if ( degrees == 0.0f )
                    return DevCommandFailure::make( "the angle is relative to the current yaw - 0 turns nothing" ); // 절대 요로 알고 적은 `object.turn X 0` 이 조용히 지나갔다
                const expected<SceneComponent*, DevCommandFailure> scene = findSceneComponent( listArgument[0] );
                if ( scene.has_value() == false )
                    return DevCommandFailure::make( scene.error() );
                SceneComponent* const pScene   = *scene;
                float3                rotation = pScene->getLocalRotation();
                rotation._y += degrees * MathUtil::kDegreeToRadian;
                pScene->setLocalRotation( rotation );
                return DevCommandReply::okFormat( "turned %#", listArgument[0] );
            }

            /** @brief 이름 붙은 오브젝트를 켜고 끕니다(`GameObject::setActive` — 시나리오가 트리거 · 지역 안에서 끈 대상의 이탈, 다시 켠 대상의 진입을 본다). */
            static DevCommandResult runObjectActive( const vector<string>& listArgument )
            {
                bool bActive = false;
                if ( StringUtil::tryParseBool( listArgument[1], bActive ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<GameObject*> found = AutomationTarget::findInActiveScene( listArgument[0] );
                if ( found.has_value() == false )
                    return DevCommandFailure::make( found.error() );
                ( *found )->setActive( bActive );
                return DevCommandReply::okFormat( "%#%#", bActive ? "activated " : "deactivated ", listArgument[0] );
            }

            /**
             * @brief `object.damage` — 이름 붙은 파괴 오브젝트에 메시 공간의 반경 피해 사건 하나를 줍니다.
             * @details 클라이언트에서도 적용된다(서버가 보낸 사건과 같은 길, 권한을 묻지 않는다) — 시나리오가 한쪽 구조만 어긋나게 해 해시 복구를 본다.
             */
            static DevCommandResult runObjectDamage( const vector<string>& listArgument )
            {
                DestructionDamageEvent damage;
                damage._type         = DestructionDamageType::Radial;
                const bool bRead     = DevCommandRegistrySubsystem::readFloat3Argument( listArgument, 1, damage._position ) && StringUtil::parseFloat( listArgument[4], damage._strain ) && StringUtil::parseFloat( listArgument[5], damage._radius );
                const bool bPositive = damage.isFinite() && damage._strain > 0.0f && damage._radius > 0.0f;
                if ( bRead == false || bPositive == false )
                    return DevCommandFailure::invalidArguments();
                const expected<FractureBaseComponent*> found = AutomationTarget::findComponentInActiveScene<FractureBaseComponent>( listArgument[0] );
                if ( found.has_value() == false )
                    return DevCommandFailure::make( found.error() );
                ( *found )->applyDamage( damage );
                SW_LOG_INFO_ID( "SceneInspect.ObjectDamaged", "object.damage: '%#' takes the damage at the next physics frame", listArgument[0] );
                return DevCommandReply::okFormat( "damaged %#", listArgument[0] );
            }

            /** @brief 이름 붙은 오브젝트를 지웁니다. 시나리오가 트리거 · 지역 안에서 지운 대상의 이탈(로그아웃 · 죽음)을 본다. */
            static DevCommandResult runObjectDestroy( const vector<string>& listArgument )
            {
                const expected<GameObject*> found = AutomationTarget::findInActiveScene( listArgument[0] );
                if ( found.has_value() == false )
                    return DevCommandFailure::make( found.error() );
                GameObjectManager* const pManager = ( *found )->getMutableManager();
                if ( pManager == nullptr )
                    return DevCommandFailure::makeFormat( "'%#' has no manager", listArgument[0] );
                pManager->destroyGameObject( *found );
                return DevCommandReply::okFormat( "destroyed %#", listArgument[0] );
            }
        };
    } // namespace

    SW_DEV_COMMAND( SceneTree, "scene.tree", "scene.tree [limit]", "List the objects of the active scene (id, name, parent, active, components)", &SceneInspectDevCommandsInternal::runTree );
    SW_DEV_COMMAND( ObjectDump, "object.dump", "object.dump <object>", "Print the components and property values of a named object of the active scene",
                    &SceneInspectDevCommandsInternal::runObjectDump );
    SW_DEV_COMMAND( Teleport, "teleport", "teleport <object> <x> <y> <z>", "Teleport a named object of the active scene", &SceneInspectDevCommandsInternal::runTeleport );
    SW_DEV_COMMAND( Move, "move", "move <object> <x> <y> <z>", "Move a named object of the active scene without teleporting (keeps motion history)", &SceneInspectDevCommandsInternal::runMove );
    SW_DEV_COMMAND( ObjectPlace, "object.place", "object.place <object> <x> <y> <z>", "Teleport a named object of the active scene to a local position and stop its motion (scenarios move the camera to change LOD)",
                    &SceneInspectDevCommandsInternal::runObjectPlace );
    SW_DEV_COMMAND( ObjectMove, "object.move", "object.move <object> <x> <y> <z>", "Move a named object of the active scene to a local position as ordinary motion, not a teleport (trail and drag checks)",
                    &SceneInspectDevCommandsInternal::runObjectMove );
    SW_DEV_COMMAND( ObjectTurn, "object.turn", "object.turn <object> <yaw degrees>", "Turn a named object of the active scene by an angle relative to its current yaw in one frame (spring hair and cloth checks)",
                    &SceneInspectDevCommandsInternal::runObjectTurn );
    SW_DEV_COMMAND( ObjectActive, "object.active", "object.active <object> <0|1>", "Deactivate or activate a named object of the active scene (trigger and zone exit and enter checks)",
                    &SceneInspectDevCommandsInternal::runObjectActive );
    SW_DEV_COMMAND( ObjectDamage, "object.damage", "object.damage <object> <x> <y> <z> <strain> <radius>", "Damage a named destructible of the active scene at a point in its mesh space (also on a client, which then drifts from the server)",
                    &SceneInspectDevCommandsInternal::runObjectDamage );
    SW_DEV_COMMAND( ObjectDestroy, "object.destroy", "object.destroy <object>", "Destroy a named object of the active scene (trigger and zone exit checks - logout, death)",
                    &SceneInspectDevCommandsInternal::runObjectDestroy );
} // namespace sw
