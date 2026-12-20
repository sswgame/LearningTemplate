#include "pch.h"

#include "Dev/Engine/Console/GameplayDebugTarget.h"

#include "Core/String/StringUtil.h"

#include "Dev/Engine/Console/DebugHUDRegistrySubsystem.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Scene/SceneSubsystem.h"

namespace sw
{
    void GameplayDebugTarget::addTargetLine( DebugHUDSectionWriter& writer, const Component* pComponent, const utf8* pNoneText )
    {
        writer.addLine( "target", pComponent == nullptr ? string_view( pNoneText ) : pComponent->getOwnerName().view() );
    }

    // 씬 매니저와 HUD 레지스트리는 엔진 범위 서비스다(GameVisible). 게임 범위 찾기(`game::findSubsystem`)도 결국 이 범위에 닿아 엔진 창구로 바로 찾는다.
    GameObjectHandle GameplayDebugTarget::getTarget()
    {
        const DebugHUDRegistrySubsystem* const pRegistry = engine::findSubsystem<DebugHUDRegistrySubsystem>();
        return pRegistry != nullptr ? pRegistry->getTarget() : GameObjectHandle{}; // 엔진 서비스가 없는 실행(테스트)은 대상이 없다
    }

    void GameplayDebugTarget::setTarget( GameObjectHandle target )
    {
        if ( DebugHUDRegistrySubsystem* const pRegistry = engine::findSubsystem<DebugHUDRegistrySubsystem>() )
            pRegistry->setTarget( target );
    }

    const GameObject* GameplayDebugTarget::findTargetObject( const GameObjectManager& manager )
    {
        const GameObjectHandle target = getTarget();
        return target.isValid() ? manager.resolveGameObject( target ) : nullptr;
    }

    const GameObject* GameplayDebugTarget::findLowestIDOwner( const SceneIterationKey& key, const GameObjectManager& manager, const TypeInfo& type )
    {
        const GameObject* pLowest = nullptr;
        // 버킷 순회는 차례를 약속하지 않는다 — 실행마다 같은 것을 고르게 오브젝트 번호로 정한다.
        manager.forEachComponentOfType( key, &type, [&pLowest]( const Component* pComponent )
        {
            const GameObject* const pOwner = pComponent->getOwner();
            if ( pComponent->isPendingDestroy() || pOwner == nullptr )
                return;
            if ( pLowest == nullptr || pOwner->getObjectID() < pLowest->getObjectID() )
                pLowest = pOwner;
        } );
        return pLowest;
    }

    string GameplayDebugTarget::getTargetName()
    {
        const GameObjectManager* const pManager = engine::findActiveObjectManager();
        const GameObject* const        pTarget  = pManager != nullptr ? findTargetObject( *pManager ) : nullptr;
        return pTarget != nullptr ? string( pTarget->getName().c_str() ) : string{};
    }

    expected<GameObjectHandle> GameplayDebugTarget::resolveTargetArgument( const GameObjectManager& manager, string_view argument )
    {
        const string_view idText = ( argument.empty() == false && argument[0] == '#' ) ? argument.substr( 1 ) : argument;
        uint64            objectID{ 0 };
        if ( StringUtil::parseUint64( idText, objectID ) )
        {
            const GameObject* const pObject = objectID != 0 ? manager.findGameObjectByID( objectID ) : nullptr;
            if ( pObject != nullptr )
                return pObject->getHandle();
            return unexpected( Error{ ErrorKind::NotFound, "no object with id", idText } );
        }
        // 이름은 고르는 입구다 — 겹치면 아무것도 고르지 않고 id 를 알린다(첫 것을 고르면 다른 오브젝트를 조용히 본다).
        const hashed_string                      name( argument );
        GameObjectHandle                         found;
        StringBuilder<constant::buffer::kMax256> listID;
        uint32                                   matchCount = 0;
        vector<const GameObject*>                listSameBase;
        manager.findGameObjectsByBaseName( GameObjectManager::computeBaseName( argument ), listSameBase ); // 밑 이름 색인 — 씬을 돌지 않는다
        for ( const GameObject* pObject : listSameBase )
        {
            if ( ( pObject->getName() == name ) == false )
                continue;
            ++matchCount;
            found = pObject->getHandle();
            listID.appendFormat( " #%#", pObject->getObjectID() );
        }
        if ( matchCount == 1 )
            return found;
        if ( matchCount == 0 )
            return unexpected( Error{ ErrorKind::NotFound, "no object named", argument } );
        return unexpected( Error{ ErrorKind::InvalidArgument, "several objects have this name, pick one by #id:", listID.view() } );
    }
} // namespace sw
