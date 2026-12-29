#include "pch.h"

#include "Dev/Engine/System/Console/GameplayDebugTarget.h"

#include "Core/String/StringUtil.h"

#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw
{
    void GameplayDebugTarget::addTargetLine( DebugHUDSectionWriter& writer, const Component* pComponent, const utf8* pNoneText )
    {
        writer.addLine( "target", pComponent == nullptr ? string_view( pNoneText ) : pComponent->getOwnerName().view() );
    }

    // 씬 매니저와 HUD 레지스트리는 엔진 범위 서비스다(GameVisible). 게임 범위 찾기(`GameInstanceSubsystem::findSubsystem`)도 결국 이 범위에 닿아 엔진 창구로 바로 찾는다.
    GameObjectHandle GameplayDebugTarget::getTarget()
    {
        return engine::EngineScopeUtil::getSubsystem<DebugHUDRegistrySubsystem>().getTarget();
    }

    void GameplayDebugTarget::setTarget( GameObjectHandle target )
    {
        engine::EngineScopeUtil::getSubsystem<DebugHUDRegistrySubsystem>().setTarget( target );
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
            const GameObject& owner = pComponent->getOwner();
            if ( pComponent->isPendingDestroy() )
                return;
            if ( pLowest == nullptr || owner.getObjectID() < pLowest->getObjectID() )
                pLowest = &owner;
        } );
        return pLowest;
    }

    string GameplayDebugTarget::getTargetName()
    {
        const GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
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
            return unexpected( Error{ ErrorType::NotFound, "no object with id", idText } );
        }
        // 이름은 고르는 입구다 — 겹치면 아무것도 고르지 않고 id 를 알린다(첫 것을 고르면 다른 오브젝트를 조용히 본다).
        const hashed_string                      name( argument );
        GameObjectHandle                         found;
        StringBuilder<constant::buffer::kMax256> listID;
        uint32                                   matchCount = 0;
        vector<const GameObject*>                listSameBase;
        manager.collectGameObjectsByBaseName( GameObjectManager::computeBaseName( argument ), listSameBase ); // 밑 이름 색인 — 씬을 돌지 않는다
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
            return unexpected( Error{ ErrorType::NotFound, "no object named", argument } );
        return unexpected( Error{ ErrorType::InvalidArgument, "several objects have this name, pick one by #id:", listID.view() } );
    }
} // namespace sw
