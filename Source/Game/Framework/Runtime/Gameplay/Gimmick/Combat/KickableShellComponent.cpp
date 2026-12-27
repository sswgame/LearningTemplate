#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/KickableShellComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Character/Hit/CharacterHitResult.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"

namespace sw
{
    namespace
    {
        constexpr float32 kShellReachHeight = 1.2f; ///< 닿음을 재는 위아래 한도(m)
        constexpr float32 kShellWallRayLift = 0.2f; ///< 바닥을 스치지 않게 벽 광선을 이만큼 올린다(m)
    } // namespace

    KickableShellComponent::KickableShellComponent( GameObject& owner )
        : Component{ owner }
        , _listTagged{}
    {
    }

    KickShellTouch KickableShellComponent::computeTouch( KickShellState state, bool bFromAbove )
    {
        if ( state == KickShellState::Idle )
            return KickShellTouch::Kick;
        if ( bFromAbove == false )
            return KickShellTouch::Damage;
        return state == KickShellState::Walking ? KickShellTouch::Stomp : KickShellTouch::Stop;
    }

    void KickableShellComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &KickableShellComponent::stepOnce );
    }

    void KickableShellComponent::stepOnce()
    {
        move();
        scanTouches();
    }

    void KickableShellComponent::touch( GameObject& other )
    {
        const SceneComponent* const pScene = findOwnerScene();
        const SceneComponent* const pOther = other.getPrimarySceneComponent();
        if ( pScene == nullptr || pOther == nullptr )
            return;
        const float3           away     = pScene->getWorldPosition() - pOther->getWorldPosition();
        const optional<float3> velocity = GimmickUtil::findBodyVelocity( other );
        const bool             bFalling = velocity.has_value() == false || velocity->_y <= 0.0f;
        const KickShellTouch   result   = computeTouch( _state, bFalling && -away._y >= _stompHeight );
        if ( result == KickShellTouch::Damage )
        {
            GimmickUtil::applyDamage( other, &getOwner(), hashed_string( "Shell" ), _damage );
            return;
        }
        if ( result == KickShellTouch::Kick )
        {
            float3 flat{ away._x, 0.0f, away._z };
            if ( flat.getLength() > MathUtil::kEpsilon )
                _direction = flat.normalized();
            _state = KickShellState::Sliding;
            ++_kickCount;
            return;
        }
        _state = KickShellState::Idle;
        if ( velocity.has_value() )
            GimmickUtil::launchBody( other, float3{ velocity->_x, _bounceSpeed, velocity->_z } );
    }

    void KickableShellComponent::move()
    {
        SceneComponent* const pScene = findOwnerScene();
        float32               speed  = 0.0f;
        if ( _state == KickShellState::Sliding )
            speed = _slideSpeed;
        else if ( _state == KickShellState::Walking )
            speed = _walkSpeed;
        if ( pScene == nullptr || speed <= 0.0f )
            return;
        const float32 distance = speed * kTickInterval.toSecondsFloat32();
        if ( const GameObjectManager* const pManager = findManager() )
        {
            const float3       origin = pScene->getWorldPosition() + float3{ 0.0f, kShellWallRayLift, 0.0f };
            CharacterHitResult hit;
            const bool         bHit = CharacterHitResult::raycast3D( *pManager, origin, _direction, distance + _reach * 0.5f, CharacterHitResult::kAllLayers, getOwner().getObjectID(), hit );
            // 밟는 쪽 · 적의 몸은 벽이 아니다 — 닿음으로 따로 잰다.
            const bool bCharacter = bHit && hit._pObject != nullptr && ( hit._pObject->getTags().hasAnyTag( _touchTags ) || hit._pObject->getTags().hasAnyTag( _foeTags ) );
            if ( bHit && bCharacter == false )
            {
                _direction = _direction * -1.0f;
                ++_bounceCount;
                return;
            }
        }
        pScene->setLocalPosition( pScene->getLocalPosition() + _direction * distance );
    }

    void KickableShellComponent::scanTouches()
    {
        const GameObjectManager* const pManager = findManager();
        const SceneComponent* const    pScene   = findOwnerScene();
        if ( pManager == nullptr || pScene == nullptr )
            return;
        const float3 position = pScene->getWorldPosition();
        const auto   isWithin = [this, &position]( const GameObject& object )
        {
            const SceneComponent* const pOther = object.getPrimarySceneComponent();
            const bool                  bSelf  = object.getObjectID() == getOwner().getObjectID();
            const bool                  bGone  = pOther == nullptr || pOther->isActiveInHierarchy() == false;
            if ( bSelf || bGone )
                return false;
            const float3 other = pOther->getWorldPosition();
            return MathUtil::abs( other._y - position._y ) <= kShellReachHeight && float3::getHorizontalDistance( position, other ) <= _reach;
        };

        if ( _state == KickShellState::Sliding && _foeTags.getTagCount() > 0 )
        {
            pManager->getTagIndex().findObjectsWithTags( _foeTags, _listTagged );
            for ( GameObject* const pFoe : _listTagged )
            {
                if ( isWithin( *pFoe ) == false )
                    continue;
                GimmickUtil::setBodyActive( *pFoe, false, nullptr ); // 꺼진 몸은 다음부터 닿지 않는다
                ++_strikeCount;
            }
        }
        if ( _touchTags.getTagCount() == 0 )
            return;
        pManager->getTagIndex().findObjectsWithTags( _touchTags, _listTagged );
        for ( GameObject* const pOther : _listTagged )
        {
            const GameObjectHandle handle = pOther->getHandle();
            if ( isWithin( *pOther ) == false )
            {
                (void)VectorUtil::removeSingleSwap( _listInside, handle );
                continue;
            }
            if ( VectorUtil::contains( _listInside, handle ) )
                continue;
            _listInside.push_back( handle );
            touch( *pOther );
        }
    }
} // namespace sw
