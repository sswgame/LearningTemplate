#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Law/IWantedLevelSource.h"

#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

namespace sw
{
    const IWantedLevelSource* IWantedLevelSource::findInScene( const GameObjectManager* pManager )
    {
        if ( pManager == nullptr )
            return nullptr;
        const ComponentRegistry::InterfaceView<IWantedLevelSource> view = pManager->getComponentRegistry().getAllInterfaces<IWantedLevelSource>();
        if ( view.size() == 0 )
            return nullptr;
        if ( view.size() == 1 )
            return view[0];
        // 조건을 걸음마다 읽는 디렉터가 부른다 — 같은 줄을 쏟지 않는다.
        SW_LOG_ERROR_ONCE_ID( "WantedLevelSource.Several", "the scene has more than one wanted level source ('%#', '%#') - the condition 'wanted' reads nothing",
                              view.getComponent( 0 )->getOwnerName().c_str(), view.getComponent( 1 )->getOwnerName().c_str() );
        return nullptr;
    }
} // namespace sw
