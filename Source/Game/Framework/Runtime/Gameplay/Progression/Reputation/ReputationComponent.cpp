#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationComponent.h"

#include "Core/Base/BuildConfig.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        /** @brief 평판을 모든 게임의 상태 스냅샷에 싣습니다(게임마다 올리지 않는다 — 형제 `PlayerStateComponent` 와 같다). */
        const StatefulComponentAutoRegister<ReputationComponent> s_reputationStateRegistration{ "ReputationComponent" };
    } // namespace

    ReputationComponent::ReputationComponent( GameObject& owner )
        : Component{ owner }
        , _catalog{}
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
        _reputation.emplace( catalog );
        return _restore.open( *this );
    }

    GameStateInitResult ReputationComponent::initializeLike( const ReputationComponent& leader )
    {
        const ReputationCatalog* const pCatalog = leader._catalog.findBound();
        return pCatalog != nullptr ? initialize( *pCatalog ) : GameStateInitResult::Refused;
    }

    void ReputationComponent::relinkCatalog()
    {
        _restore.relinkCatalog( *this, _catalog, [this]( const ReputationCatalog& catalog )
        { _reputation.emplace( catalog ); } );
    }

    optional<ReputationState> ReputationComponent::makeReputation() const
    {
        const ReputationCatalog* const pBound = _catalog.findBound();
        return ReputationState{ pBound != nullptr ? *pBound : ReputationCatalog::getEmpty() };
    }

    void ReputationComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _bOpenAtBeginPlay == SW_FALSE || _restore.isOpen() )
            return; // 이미 열렸으면(디렉터가 카탈로그로 열었다) 그대로 둔다
        if ( _catalogPath.empty() )
        {
            // 카탈로그를 빌리지 않은 평판이다: 세력 정의 없이 값만 센다(모르는 세력은 범위 0..1000 에 단계 없음)
            _reputation.emplace( ReputationCatalog::getEmpty() );
        }
        else
        {
            _catalog.bind( _catalogPath.load() );
            const ReputationCatalog* const pCatalog = _catalog.findBound();
            if ( pCatalog == nullptr )
                return; // 읽기 실패는 캐시가 알린다. 값만 세는 평판으로 바꿔 열지 않는다
            _reputation.emplace( *pCatalog );
        }
        (void)_restore.open( *this );
    }

    void ReputationComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _restore.isOpen() == false )
            return;
        _catalog.deferRelinkWhenStale<&ReputationComponent::relinkCatalog>( context, *this );
        const GameStateComponent* const pWorld = GameStateComponent::findOpen( findManager() );
        if ( pWorld == nullptr )
            return; // 월드 시계가 없는 씬은 날이 넘어가지 않는다
        for ( const WorldClockEvent& clockEvent : pWorld->getClockEvents() )
        {
            if ( clockEvent._type == WorldClockEvent::Type::DayChanged )
                _reputation->advanceDay(); // 열린 뒤에만 틱이 돈다(위의 `isOpen` 검사)
        }
    }

    void ReputationComponent::serializeState( StateIO& io )
    {
        _restore.serializeSlot( io, *this, _reputation, [this]
        { return makeReputation(); } );
    }
} // namespace sw
