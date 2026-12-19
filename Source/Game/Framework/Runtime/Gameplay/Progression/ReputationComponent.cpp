#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/ReputationComponent.h"

#include "Core/Base/BuildConfig.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        /** @brief 평판을 모든 게임의 상태 스냅샷에 싣습니다(게임마다 올리지 않는다 — 형제 `PlayerStateComponent` 와 같다). */
        const StatefulComponentRegistrar<ReputationComponent> s_reputationStateRegistration{ "ReputationComponent" };
    } // namespace

    ReputationComponent::ReputationComponent()
        : _catalog{}
        , _restore{}
        , _bOpenAtBeginPlay{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    ReputationComponent::~ReputationComponent() = default;

    GameStateInitResult ReputationComponent::initialize( const ReputationCatalog& catalog )
    {
        if ( _restore.isOpen() )
            return GameStateInitResult::AlreadyInitialized; // 앞 디렉터가 연 평판을 다시 비우지 않는다
        _catalog.bindLive( catalog );
        _reputation.initialize( catalog );
        return _restore.open( *this );
    }

    void ReputationComponent::relinkCatalog()
    {
        _restore.relinkCatalog( *this, _catalog, [this]( const ReputationCatalog& catalog )
        { _reputation.initialize( catalog ); } );
    }

    void ReputationComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _bOpenAtBeginPlay == SW_TRUE )
            (void)_restore.open( *this ); // 카탈로그를 빌리지 않은 평판이다. 이미 열렸으면 open 이 그대로 둔다
    }

    void ReputationComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _restore.isOpen() == false )
            return;
        if ( _catalog.isStale() )
        {
            context.deferPostTickOnComponent( *this, []( ReputationComponent& reputation )
            { reputation.relinkCatalog(); } );
        }
        const GameStateComponent* const pWorld = GameStateComponent::findOpen( findManager() );
        if ( pWorld == nullptr )
            return; // 월드 시계가 없는 씬은 날이 넘어가지 않는다
        for ( const WorldClockEvent& clockEvent : pWorld->getClockEvents() )
        {
            if ( clockEvent._kind == WorldClockEvent::Kind::DayChanged )
                _reputation.advanceDay();
        }
    }

    void ReputationComponent::serializeState( StateIO& io )
    {
        const bool bNothingToWrite = io.isWriting() && ( _restore.writeHeldBytes( io ) || _restore.isOpen() == false );
        if ( bNothingToWrite )
            return; // 들고 있던 바이트를 썼거나 아직 열지 않았다(빈 판을 실으면 다음 열기가 새 판 대신 복원이 되어 시작값을 건너뛴다)
        io.reflected( *this );
        io.end();
    }
} // namespace sw
