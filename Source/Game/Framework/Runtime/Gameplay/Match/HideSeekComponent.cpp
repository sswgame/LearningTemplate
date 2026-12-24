#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/HideSeekComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/ComponentFrameSystem.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Gameplay/Match/TagProximity.h"

namespace sw
{
    class HideSeekSystem final : public ComponentFrameSystem<HideSeekSystem, HideSeekComponent, &HideSeekComponent::advancePending>
    {
    public:
        /** @brief 매니저의 프레임 시스템 키입니다. */
        static constexpr const utf8* kFrameSystemKey = "HideSeekSystem";
    };
} // namespace sw

namespace sw
{
    HideSeekComponent::HideSeekComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void HideSeekComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &HideSeekComponent::queueStep );
    }

    void HideSeekComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        (void)HideSeekSystem::getOrCreate( manager );
    }

    void HideSeekComponent::onUnregister( GameObjectManager& manager )
    {
        Component::onUnregister( manager );
        HideSeekSystem::releaseIfUnused( manager );
    }

    bool HideSeekComponent::isNearSeeker( const GameObject& target ) const
    {
        for ( const GameObject* pPlayer : _listPlayer )
        {
            const bool bSeeker = VectorUtil::contains( _listSeeker, pPlayer->getObjectID() );
            if ( bSeeker && TagProximity::isWithin( *pPlayer, target, _catchRadius ) )
                return true;
        }
        return false;
    }

    void HideSeekComponent::startRound()
    {
        _listSeeker.clear();
        _listPickedDecoy.clear();
        _winner           = kNoTeam;
        _wrongPickCount   = 0;
        _elapsed          = 0.0f;
        _restElapsed      = 0.0f;
        const int32 first = HideSeekState::chooseFirstSeeker( _round, static_cast<int32>( _listPlayer.size() ) );
        _listSeeker.push_back( _listPlayer[static_cast<size_t>( first )]->getObjectID() );
        _seekerCount = 1;
    }

    void HideSeekComponent::advanceStep()
    {
        const float32 step = kTickInterval.toSecondsFloat32();
        if ( _listSeeker.empty() )
            startRound();
        if ( _winner != kNoTeam )
        {
            if ( _round + 1 >= _roundCount )
                return;
            _restElapsed += step;
            if ( _restElapsed < _intermission.toSecondsFloat32() )
                return;
            ++_round;
            startRound();
        }

        HideSeekState state;
        state._elapsed        = _elapsed;
        state._wrongPickCount = _wrongPickCount;
        for ( const GameObject* pPlayer : _listPlayer )
        {
            const uint64 id = pPlayer->getObjectID();
            if ( VectorUtil::contains( _listSeeker, id ) == false && isNearSeeker( *pPlayer ) )
                _listSeeker.push_back( id );
        }
        for ( const GameObject* pDecoy : _listDecoy )
        {
            const uint64 id = pDecoy->getObjectID();
            if ( VectorUtil::contains( _listPickedDecoy, id ) || isNearSeeker( *pDecoy ) == false )
                continue;
            _listPickedDecoy.push_back( id );
            state.addWrongPick( _wrongPenalty.toSecondsFloat32() );
        }
        // 판 밖으로 나간 술래는 목록에 남으므로 수를 견주지 않고 남은 숨는 사람을 센다.
        const bool bAllCaught = ContainerUtil::containsIf( _listPlayer, [this]( const GameObject* pPlayer )
        { return VectorUtil::contains( _listSeeker, pPlayer->getObjectID() ) == false; } ) == false;
        state.advance( _seekTime.toSecondsFloat32(), bAllCaught, StepSeconds{ step } );
        _elapsed        = state._elapsed;
        _wrongPickCount = state._wrongPickCount;
        _winner         = state._winner;
        _seekerCount    = static_cast<int32>( _listSeeker.size() );
    }

    void HideSeekComponent::advancePending( GameObjectManager& manager )
    {
        TagProximity::collectWithin( manager, _playerTags, getOwner(), _arenaRadius, _listPlayer );
        TagProximity::collectWithin( manager, _decoyTags, getOwner(), _arenaRadius, _listDecoy );
        // 술래 차례는 오브젝트 번호 차례다.
        VectorUtil::sort( _listPlayer, []( const GameObject* pLeft, const GameObject* pRight )
        { return pLeft->getObjectID() < pRight->getObjectID(); } );
        // 술래 하나와 숨는 사람 하나가 있어야 판이 선다.
        if ( _listPlayer.size() < 2 )
        {
            _pendingStepCount = 0;
            return;
        }
        for ( ; _pendingStepCount > 0; --_pendingStepCount )
        {
            advanceStep();
        }
    }
} // namespace sw
