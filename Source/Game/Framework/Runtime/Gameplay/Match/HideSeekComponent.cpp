#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/HideSeekComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/Math.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

namespace sw
{
    namespace
    {
        struct HideSeekComponentInternal
        {
            /** @brief 두 오브젝트의 수평 거리가 @p radius 안이면 true 입니다. 씬 컴포넌트가 없으면 false 입니다. */
            static bool isWithin( const GameObject& from, const GameObject& to, float32 radius )
            {
                const SceneComponent* pFrom = from.getPrimarySceneComponent();
                const SceneComponent* pTo   = to.getPrimarySceneComponent();
                if ( pFrom == nullptr || pTo == nullptr )
                    return false;
                float3 offset = pTo->getWorldPosition() - pFrom->getWorldPosition();
                offset._y     = 0.0f;
                return offset.getLength() <= radius;
            }
        };
    } // namespace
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
        context.deferPostTickOnComponent( *this, []( HideSeekComponent& game, GameObjectManager& manager )
        { game.advance( manager ); } );
    }

    void HideSeekComponent::collectInArena( const GameObjectManager& manager, const TagContainer& tags, vector<GameObject*>& outListObject )
    {
        manager.getTagIndex().findObjectsWithTags( tags, outListObject );
        VectorUtil::removeIf( outListObject, [this]( const GameObject* pObject )
        { return pObject->isActiveInHierarchy() == false || HideSeekComponentInternal::isWithin( getOwner(), *pObject, _arenaRadius ) == false; } );
        VectorUtil::sort( outListObject, []( const GameObject* pLeft, const GameObject* pRight )
        { return pLeft->getObjectID() < pRight->getObjectID(); } );
    }

    bool HideSeekComponent::isNearSeeker( const GameObject& target ) const
    {
        for ( const GameObject* pPlayer : _listPlayer )
        {
            const bool bSeeker = VectorUtil::contains( _listSeeker, pPlayer->getObjectID() );
            if ( bSeeker && HideSeekComponentInternal::isWithin( *pPlayer, target, _catchRadius ) )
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
        state.advance( _seekTime.toSecondsFloat32(), _listSeeker.size() >= _listPlayer.size(), StepSeconds{ step } );
        _elapsed        = state._elapsed;
        _wrongPickCount = state._wrongPickCount;
        _winner         = state._winner;
        _seekerCount    = static_cast<int32>( _listSeeker.size() );
    }

    void HideSeekComponent::advance( GameObjectManager& manager )
    {
        collectInArena( manager, _playerTags, _listPlayer );
        collectInArena( manager, _decoyTags, _listDecoy );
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
