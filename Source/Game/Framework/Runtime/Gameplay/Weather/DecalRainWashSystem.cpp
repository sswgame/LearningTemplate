#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Weather/DecalRainWashSystem.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Visual/Component/DecalComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"

#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/World/Environment/WeatherShelter.h"
#include "Game/Framework/Runtime/World/Environment/WeatherState.h"

namespace sw
{
    DecalRainWashSystem::DecalRainWashSystem()
        : _listHandleScratch{}
        , _pendingSeconds{ 0.0f }
        , _precipitationValue{ WeatherState::kWetnessValueName } // 이름은 생성자가 만든다(정적 초기화에는 이름 풀이 없다)
        , _userCount{ 0 }
    {
    }

    DecalRainWashSystem* DecalRainWashSystem::find( const GameObjectManager& manager )
    {
        return manager.findFrameSystem<DecalRainWashSystem>();
    }

    DecalRainWashSystem& DecalRainWashSystem::acquire( GameObjectManager& manager )
    {
        DecalRainWashSystem& system = manager.getOrCreateFrameSystem<DecalRainWashSystem>();
        ++system._userCount;
        return system;
    }

    void DecalRainWashSystem::release( GameObjectManager& manager )
    {
        // 매니저를 비울 때는 프레임 시스템이 먼저 떨어진다 — 없으면 뗄 것이 없다.
        DecalRainWashSystem* pSystem = find( manager );
        if ( pSystem == nullptr )
            return;
        SW_ASSERT( pSystem->_userCount > 0 );
        if ( pSystem->_userCount == 0 )
            return;
        --pSystem->_userCount;
        if ( pSystem->_userCount == 0 )
            manager.removeFrameSystem<DecalRainWashSystem>();
    }

    void DecalRainWashSystem::runMain( GameObjectManager& manager, GameSeconds deltaTime )
    {
        if ( deltaTime <= GameSeconds{} )
            return;
        _pendingSeconds += deltaTime.count();
        if ( _pendingSeconds < kWashIntervalSeconds.toSecondsFloat32() ) // 누적기(`_pendingSeconds`)와 같은 float 로 견준다
            return;
        const float32 seconds = _pendingSeconds;
        _pendingSeconds       = 0.0f;
        manager.deferFrameSystemPass<DecalRainWashSystem>( [seconds]( DecalRainWashSystem& system, GameObjectManager& owner )
        { system.runWashPass( owner, seconds ); } );
    }

    SceneFrameAccess DecalRainWashSystem::getFrameAccess() const
    {
        // 감사: 틱 뒤 큐에 일을 넣을 뿐이다. 붙인 순서를 지키려고 게임 스레드에 둔다(레인 안전을 선언하지 않는다).
        return SceneFrameAccess{};
    }

    void DecalRainWashSystem::runWashPass( GameObjectManager& manager, float32 seconds )
    {
        // 비: 날씨 값 × 하늘이 열렸는지. 날씨가 없는 씬은 비가 없다(판 상태가 날씨를 열지 않았다).
        const float32 precipitation = MathUtil::max( 0.0f, GameStateComponent::readWeather( manager, _precipitationValue ) );
        if ( precipitation <= 0.0f || seconds <= 0.0f )
            return;
        // 씻김이 데칼을 지울 수 있다 — 도는 목록은 핸들 사본이라 지워진 데칼을 다시 찾지 않는다.
        manager.forEachActiveRegistered<DecalComponent>( _listHandleScratch, [&manager, precipitation, seconds]( DecalComponent& decal )
        {
            if ( decal.getRainWashPerSecond() <= 0.0f )
                return; // 비가 씻지 않는 데칼(칠한 선 · 그을음)
            const GameObject* const pOwner = decal.getOwner();
            if ( WeatherShelter::isSheltered( manager, decal.getWorldPosition(), WeatherShelter::kShelterDistance, pOwner != nullptr ? pOwner->getObjectID() : 0u ) == false )
                decal.applyRainWash( precipitation, seconds );
        } );
    }
} // namespace sw
