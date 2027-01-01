#include "pch.h"

#include "Game/Samples/Hub/Network/IHubServer.h"

#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    // ------------------------------------------------------------------------------
    // HubPlayerController — `Server` 함수 몸은 서버가 건 허브에 넘겨 판정을 알리고, `Client` 함수 몸은 받은 값을 적는다
    // ------------------------------------------------------------------------------
    void HubPlayerController::attackCreature( uint32 creatureID )
    {
        if ( _pWorld != nullptr )
            _onAction( *this, _pWorld->attackCreature( _avatarID, creatureID ) );
    }

    bool HubPlayerController::validateAttackCreature( uint32 creatureID ) const
    {
        return _pWorld != nullptr && _pWorld->isPlacementOfType( creatureID, HubPlacementType::Creature );
    }

    void HubPlayerController::gatherHerb( uint32 herbID )
    {
        if ( _pWorld != nullptr )
            _onAction( *this, _pWorld->gatherHerb( _avatarID, herbID ) );
    }

    bool HubPlayerController::validateGatherHerb( uint32 herbID ) const
    {
        return _pWorld != nullptr && _pWorld->isPlacementOfType( herbID, HubPlacementType::Herb );
    }

    void HubPlayerController::inviteToParty( uint32 avatarID )
    {
        if ( _pWorld != nullptr )
            _onAction( *this, _pWorld->inviteToParty( _avatarID, avatarID ) );
    }

    bool HubPlayerController::validateInviteToParty( uint32 avatarID ) const
    {
        return kHubNetIDRanges._avatars.contains( avatarID ) && avatarID != _avatarID;
    }

    void HubPlayerController::acceptPartyInvite( uint32 leaderAvatarID )
    {
        if ( _pWorld != nullptr )
            _onAction( *this, _pWorld->acceptPartyInvite( _avatarID, leaderAvatarID ) );
    }

    bool HubPlayerController::validateAcceptPartyInvite( uint32 leaderAvatarID ) const
    {
        return kHubNetIDRanges._avatars.contains( leaderAvatarID ) && leaderAvatarID != _avatarID;
    }

    void HubPlayerController::leaveParty()
    {
        if ( _pWorld != nullptr )
            _onAction( *this, _pWorld->leaveParty( _avatarID ) );
    }

    void HubPlayerController::receiveProgress( uint32 avatarID, int32 level, int32 experience, int32 coins, int32 herbCount, int32 defeatCount, int32 partySize, uint32 inviteFromID )
    {
        _avatarID            = avatarID;
        _shownLevel          = level;
        _shownExperience     = experience;
        _shownCoins          = coins;
        _shownHerbCount      = herbCount;
        _shownDefeatCount    = defeatCount;
        _shownPartySize      = partySize;
        _pendingInviteFromID = inviteFromID;
        SW_LOG_INFO_ID( "Hub.Progress", "[Hub] progress avatar=%# level=%# experience=%# coins=%# herbs=%# defeats=%# party=%# invite=%#", avatarID, level, experience, coins,
                        herbCount, defeatCount, partySize, inviteFromID );
    }

    void HubPlayerController::receiveActionResult( HubActionResult result, uint32 attackReadyTick )
    {
        _lastResult      = result;
        _attackReadyTick = attackReadyTick;
        ++_resultCount;
    }

    // ------------------------------------------------------------------------------
    // HubBagUpdates
    // ------------------------------------------------------------------------------
    void HubBagUpdates::bind( CharacterEquipmentComponent& bag )
    {
        _bag = WeakRef<CharacterEquipmentComponent>{ bag };
    }

    void HubBagUpdates::unbind()
    {
        _bag.reset();
        _assembly.reset();
    }

    CharacterEquipmentComponent* HubBagUpdates::findBag() const
    {
        return _bag.get();
    }

    NetHandleResult HubBagUpdates::receive( NetMessageKey<HubBagUpdateMessage>, const NetMessageContext& /*context*/, const NetStatePiece& piece )
    {
        if ( _assembly.tryAppend( piece ) == false )
            return NetHandleResult::Malformed;
        vector<uint8> bytes;
        if ( _assembly.tryTake( bytes ) == false )
            return NetHandleResult::Handled; // 나머지 조각을 기다린다
        HubBagBody body;
        if ( LayoutSerializer::read( bytes.data(), static_cast<int32>( bytes.size() ), body ) != LayoutReadResult::Ok )
            return NetHandleResult::Malformed;
        CharacterEquipmentComponent* const pBag = findBag();
        if ( pBag == nullptr )
            return NetHandleResult::Handled; // 이 씬에는 가방을 비출 장비가 없다
        if ( body._state.empty() == false )
            pBag->getDeferredStateRestore().receive( *pBag, std::move( body._state ) );
        if ( body._report._count != 0 )
            pBag->recordCommandResult( body._report._result, body._report._enhance );
        return NetHandleResult::Handled;
    }

    // ------------------------------------------------------------------------------
    // HubClientLink
    // ------------------------------------------------------------------------------
    HubClientLink::HubClientLink()
        : _agent{}
        , _remoteCalls{}
        , _view{ HubNetTypeTable::makeReceivedSet<HubNetReceiver::MMOView>() }
        , _bagUpdates{}
        , _listRejectScratch{}
        , _listEventScratch{}
        , _listSubscription{}
        , _targetSubscription{}
        , _lastBagCallSequence{ 0 }
        , _bActive{ SW_FALSE }
    {
    }

    bool HubClientLink::initialize( INetPeers& peers, NetMessageRouter& router )
    {
        _remoteCalls.initialize( &peers, router );
        _targetSubscription = _remoteCalls.registerTarget( RemoteCallTargets::kSessionTargetID, *HubPlayerController::StaticType(), &_agent );
        if ( _targetSubscription.isActive() == false )
            return false;
        _listSubscription.push_back( router.registerHandler( &_remoteCalls ) );
        _listSubscription.push_back( router.registerHandler( &_view ) );
        _listSubscription.push_back( router.registerHandler( &_bagUpdates ) );
        for ( const Subscription& subscription : _listSubscription )
        {
            if ( subscription.isActive() )
                continue;
            SW_LOG_ERROR_ID( "Hub.ClientRouterTaken", "[Hub] a message range of the hub client is already handled - the client link does not start" );
            _listSubscription.clear();
            _targetSubscription.reset();
            return false;
        }
        _bActive = SW_TRUE;
        return true;
    }

    void HubClientLink::shutdown()
    {
        _listSubscription.clear();
        _targetSubscription.reset();
        if ( CharacterEquipmentComponent* const pBag = _bagUpdates.findBag() )
            pBag->setRemoteSender( nullptr );
        _bagUpdates.unbind();
        _lastBagCallSequence = 0;
        // 같은 링크를 새 세션에 다시 세우므로(매치 서버로 옮길 때) 앞 세션의 아바타 값 · 보이던 객체를 남기지 않는다
        _agent = HubPlayerController{};
        _view.onWorldOpened( 0 );
        _listEventScratch.clear();
        _bActive = SW_FALSE;
    }

    void HubClientLink::update()
    {
        if ( _bActive == SW_FALSE )
            return;
        _listRejectScratch.clear();
        _remoteCalls.pollRejections( _listRejectScratch );
        for ( const RemoteCallRejectedBody& notification : _listRejectScratch )
        {
            SW_LOG_WARNING_ID( "Hub.CallRejected", "[Hub] the server did not take call %# (%#)", notification._sequence, static_cast<int32>( notification._error ) );
            CharacterEquipmentComponent* const pBag = notification._sequence == _lastBagCallSequence ? _bagUpdates.findBag() : nullptr;
            if ( pBag != nullptr )
                pBag->recordCommandResult( InventoryCommandResult::Refused, EnhanceResult::None ); // 몸이 불리지 않아 서버의 결과가 따로 오지 않는다
        }
        _listEventScratch.clear();
        _view.pollEvents( _listEventScratch ); // 보이는 목록은 `getView` 가 읽는다. 알림은 쌓이지 않게 비운다
    }

    uint32 HubClientLink::callServerFunction( string_view functionName, const vector<ReflectedValue>& listArgument )
    {
        if ( _bActive == SW_FALSE )
            return 0;
        return _remoteCalls.callServer( RemoteCallTargets::kSessionTargetID, *HubPlayerController::StaticType(), functionName, listArgument );
    }

    uint32 HubClientLink::callEquipmentFunction( string_view functionName, const vector<ReflectedValue>& listArgument )
    {
        if ( _bActive == SW_FALSE || _agent._avatarID == 0 )
            return 0;
        return _remoteCalls.callServer( _agent._avatarID, *CharacterEquipmentComponent::StaticType(), functionName, listArgument );
    }

    void HubClientLink::bindBag( CharacterEquipmentComponent& bag )
    {
        _bagUpdates.bind( bag );
        bag.setRemoteSender( SW_DELEGATE_METHOD( Delegate<bool( string_view, const vector<ReflectedValue>& )>, &HubClientLink::sendBagCommand, this ) );
    }

    bool HubClientLink::sendBagCommand( string_view functionName, const vector<ReflectedValue>& listArgument )
    {
        const uint32 sequence = callEquipmentFunction( functionName, listArgument );
        if ( sequence == 0 )
            return false;
        _lastBagCallSequence = sequence;
        return true;
    }

} // namespace sw
