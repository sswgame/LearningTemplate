#include "pch.h"

#include "Game/Framework/Runtime/Character/Control/Controller/RemoteControllerComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Control/Controller/PlayerControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    RemoteControllerComponent::RemoteControllerComponent( GameObject& owner )
        : ControllerComponent{ owner }
        , _received{}
        , _lastIntent{}
        , _nextInputTick{ 0 }
        , _bHasLastIntent{ SW_FALSE }
        , _bReleased{ SW_FALSE }
    {
        _received.initialize( kReceiveCapacity );
    }

    RemoteControllerComponent* RemoteControllerComponent::spawnForConnection( GameObjectManager& manager, const hashed_string& objectName, int32 connectionID, PawnComponent& pawn )
    {
        if ( connectionID < 0 )
        {
            SW_LOG_ERROR_ID( "RemoteController.SpawnNegativeConnection", "Remote controller '%#' not spawned: connection id %# is not a connection", objectName.c_str(), connectionID );
            return nullptr;
        }
        GameObject*                pObject = manager.createGameObject( objectName );
        RemoteControllerComponent* pRemote = pObject != nullptr ? attachForConnection( *pObject, connectionID ) : nullptr;
        if ( pRemote == nullptr )
        {
            if ( pObject != nullptr )
                manager.destroyGameObject( pObject );
            return nullptr;
        }
        pObject->setTransient( true ); // 존재는 연결이 정한다 — 세이브 · 핫 리로드 스냅샷에 실으면 주인 없는 조종자가 남는다
        pRemote->possess( pawn );
        return pRemote;
    }

    RemoteControllerComponent* RemoteControllerComponent::attachForConnection( GameObject& object, int32 connectionID )
    {
        RemoteControllerComponent* const pRemote = connectionID < 0 ? nullptr : object.addComponent<RemoteControllerComponent>();
        if ( pRemote == nullptr )
        {
            SW_LOG_ERROR_ID( "RemoteController.SpawnFailed", "Remote controller on '%#' could not be created for connection %#", object.getName().c_str(), connectionID );
            return nullptr;
        }
        pRemote->setInputConnection( connectionID );
        return pRemote;
    }

    bool RemoteControllerComponent::isRemoteOnlyPlayer( const GameObject& object )
    {
        return object.getComponent<RemoteControllerComponent>() != nullptr && object.getComponent<PlayerControllerComponent>() == nullptr;
    }

    void RemoteControllerComponent::onBeginPlay()
    {
        ControllerComponent::onBeginPlay();
        // 들어온 프레임에 바로 나간 연결은 시작 전에 번호를 놓았다
        if ( getInputPeer() == 0 && _bReleased == SW_FALSE )
            SW_LOG_ERROR_ID( "RemoteController.NoConnection", "Remote controller on '%#' has no connection - spawn it with RemoteControllerComponent::spawnForConnection", getOwnerName().c_str() );
    }

    void RemoteControllerComponent::receiveIntent( uint32 tick, const ControlIntent& intent )
    {
        if ( tick < _nextInputTick )
            return; // 이미 지난 틱이다 — 되풀이로 메웠다
        _received.claim( tick ) = intent;
    }

    void RemoteControllerComponent::releaseConnection()
    {
        clearInputConnection();
        _received.reset();
        _lastIntent     = ControlIntent{};
        _bHasLastIntent = false;
        _bReleased      = SW_TRUE;
    }

    void RemoteControllerComponent::produceIntent( const ControlFrameContext& /*context*/, const PawnComponent& /*pawn*/, ControlIntent& outIntent )
    {
        if ( _received.hasNewest() && _received.getNewest() >= _nextInputTick )
        {
            const uint32 newestTick = _received.getNewest();
            const uint32 firstTick  = MathUtil::max( _nextInputTick, _received.computeOldest() );
            _missingTickCount.add( firstTick - _nextInputTick ); // 고리에서 밀려난 틱
            _nextInputTick = newestTick + 1u;
            ControlIntent merged{};
            ControlIntent triggers{}; // 사건은 자기 시선 · 시각을 들고 다녀 모아도 섞이지 않는다
            bool          bRead = false;
            // 64 비트로 센다 — 받은 틱이 uint32 끝이면 32 비트 `<=` 반복은 0 으로 감겨 끝나지 않는다.
            for ( uint64 wideTick = firstTick; wideTick <= newestTick; ++wideTick )
            {
                const uint32         tick      = static_cast<uint32>( wideTick );
                const ControlIntent* pReceived = _received.find( tick );
                if ( pReceived == nullptr )
                {
                    _missingTickCount.add();
                    continue;
                }
                // 모은 발동이 의도 하나의 상한을 넘으면 이 틱부터는 다음 프레임이 읽는다. 넘긴 채 내면 기록이 그 틱의 덩이를 통째로 버린다.
                if ( bRead && triggers.canAppendTriggers( *pReceived ) == false )
                {
                    _nextInputTick = tick;
                    break;
                }
                merged = *pReceived;
                triggers.appendTriggers( *pReceived );
                bRead = true;
                _received.remove( tick );
            }
            if ( bRead )
            {
                merged._listTrigger.clear();
                _lastIntent     = merged;
                _bHasLastIntent = true;
                merged.appendTriggers( triggers );
                setControlRotation( merged._controlYaw, merged._controlPitch );
                outIntent = std::move( merged ); // 발동 목록 사본을 한 번 줄인다(원격 조종자마다 프레임마다)
                return;
            }
        }
        // 이 프레임에 새 틱이 없다 — 마지막 의도를 되풀이한다(받은 적이 없으면 서 있는다).
        if ( _bHasLastIntent == false )
            return;
        outIntent = _lastIntent;
        setControlRotation( _lastIntent._controlYaw, _lastIntent._controlPitch );
    }
} // namespace sw
