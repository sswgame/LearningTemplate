#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/Fishing/FishingMatch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Kits/Genre/Sports/Fishing/FishingCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Fishing/FishFragment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

namespace sw
{
    FishingMatch::FishingMatch()
        : _eventBuffer{}
        , _pCatalog{ nullptr }
        , _pItemCatalog{ nullptr }
    {
    }

    bool FishingMatch::initialize( const FishingCatalog& catalog, const ItemCatalog& items, uint32 seed )
    {
        // 대회 날과 물고기는 다른 파일이라 여기서 대조한다. 걸린 뒤에 싸움 수치가 없는 물고기를 만나지 않는다.
        const FishingRules& rules    = catalog.getRules();
        bool                bAnyFish = false;
        for ( const ItemDef& item : items.getAll() )
        {
            const FishFragment* const pFish   = item.findFragment<FishFragment>();
            const bool                bBiting = pFish != nullptr && pFish->_weight > 0.0f && pFish->canCatch( rules._season, rules._hour, rules._bRain );
            if ( bBiting == false )
                continue;
            if ( item.findFragment<FishFightFragment>() == nullptr )
            {
                SW_LOG_ERROR_ID( "Fishing.FishNeedsFight", "낚시 대회: 물고기 '%#' 에 <FishFight> 조각이 없어 판을 열지 않는다", item._id.c_str() );
                return false;
            }
            bAnyFish = true;
        }
        if ( bAnyFish == false )
        {
            SW_LOG_ERROR_ID( "Fishing.NoFish", "낚시 대회: 계절 '%#' %# 시에 낚이는 물고기가 없어 판을 열지 않는다", rules._season.c_str(), rules._hour );
            return false;
        }

        _pCatalog     = &catalog;
        _pItemCatalog = &items;
        _random       = DeterministicRandom32{ seed };
        _timestep     = FixedTimestep( constant::time::kDefaultFixedStepSeconds, constant::time::kDefaultMaxFrameSeconds );
        _eventBuffer.clear();
        MatchRules matchRules;
        matchRules._timeLimit = rules._timeLimit;
        _match.initialize( matchRules, getStep() );
        (void)_match.addTeam( hashed_string{ "Player" } ); // 팀 번호가 곧 참가자 번호다
        for ( const FishingRivalDef& rival : catalog.getRivals() )
        {
            (void)_match.addTeam( rival._id );
        }
        _listParticipant.clear();
        _listParticipant.resize( static_cast<size_t>( _match.getTeamCount() ) );
        return true;
    }

    void FishingMatch::setInput( int32 player, bool bHeld )
    {
        if ( VectorUtil::isValidIndex( _listParticipant, player ) == false )
            return;
        FishingParticipant& participant = _listParticipant[static_cast<size_t>( player )];
        participant._bBot               = SW_FALSE;
        participant._bHeld              = bHeld ? SW_TRUE : SW_FALSE;
    }

    void FishingMatch::setBot( int32 player )
    {
        if ( VectorUtil::isValidIndex( _listParticipant, player ) )
            _listParticipant[static_cast<size_t>( player )]._bBot = SW_TRUE;
    }

    void FishingMatch::update( GameSeconds frameTime )
    {
        const int32 stepCount = _timestep.consume( frameTime ).getCount();
        for ( int32 index = 0; index < stepCount; ++index )
        {
            step();
        }
    }

    void FishingMatch::step()
    {
        if ( _match.getPhase() != MatchPhase::InProgress )
            return;
        for ( int32 player = 0; player < static_cast<int32>( _listParticipant.size() ); ++player )
        {
            updateBotHold( player );
            updateParticipant( player );
        }
        _match.update();
    }

    int32 FishingMatch::getScore( int32 player ) const
    {
        const MatchTeam* const pTeam = _match.findTeam( player );
        return pTeam != nullptr ? pTeam->_score : 0;
    }

    int32 FishingMatch::computePlacement( int32 player ) const
    {
        const int32 score     = getScore( player );
        int32       placement = 1;
        for ( int32 other = 0; other < _match.getTeamCount(); ++other )
        {
            placement += getScore( other ) > score ? 1 : 0;
        }
        return placement;
    }

    float32 FishingMatch::getCastPower( int32 player ) const
    {
        const FishingParticipant& participant = _listParticipant[static_cast<size_t>( player )];
        return participant._phase == FishingPhase::Charging ? MathUtil::pingPong( participant._charge, 1.0f ) : 0.0f;
    }

    const FishingRivalDef& FishingMatch::getRivalDef( int32 player ) const
    {
        return _pCatalog->getRivals()[static_cast<size_t>( MathUtil::max( player - 1, 0 ) )];
    }

    void FishingMatch::updateBotHold( int32 player )
    {
        FishingParticipant& participant = _listParticipant[static_cast<size_t>( player )];
        if ( participant._bBot == SW_FALSE )
            return;
        const FishingRivalDef& rival = getRivalDef( player );
        bool                   bHold = false;
        switch ( participant._phase )
        {
            case FishingPhase::Idle:
            {
                bHold = participant._recastTimer.isActive() == false && participant._bWasHeld == SW_FALSE;
                break;
            }
            case FishingPhase::Charging:
            {
                bHold = participant._charge < participant._botCastPower;
                break;
            }
            case FishingPhase::Waiting:
            {
                if ( participant._bite.isOpen() )
                {
                    participant._botReactionTimer.update( getStep() );
                    bHold = participant._botReactionTimer.isActive() == false;
                }
                break;
            }
            case FishingPhase::Fighting:
            {
                // 두 문턱 사이에서는 하던 대로 둔다. 문턱 하나면 걸음마다 감았다 놓았다 한다.
                const bool bBetween = rival._reelTension < participant._tension && participant._tension < rival._easeTension;
                bHold               = bBetween ? participant._bHeld == SW_TRUE : participant._tension < rival._easeTension;
                break;
            }
        }
        participant._bHeld = bHold ? SW_TRUE : SW_FALSE;
    }

    void FishingMatch::updateParticipant( int32 player )
    {
        FishingParticipant& participant = _listParticipant[static_cast<size_t>( player )];
        const bool          bPressed    = participant._bHeld == SW_TRUE && participant._bWasHeld == SW_FALSE;
        participant._bWasHeld           = participant._bHeld;
        switch ( participant._phase )
        {
            case FishingPhase::Idle:
            {
                participant._recastTimer.update( getStep() );
                if ( bPressed && participant._recastTimer.isActive() == false )
                    startCharge( player );
                return;
            }
            case FishingPhase::Charging:
            {
                if ( participant._bHeld == SW_TRUE )
                    participant._charge += getStep().count() / _pCatalog->getRules()._chargeTime.toSecondsFloat32();
                else
                    castLine( player );
                return;
            }
            case FishingPhase::Waiting:
            {
                updateWaiting( player, bPressed );
                return;
            }
            case FishingPhase::Fighting:
            {
                updateFight( player );
                return;
            }
        }
    }

    void FishingMatch::startCharge( int32 player )
    {
        FishingParticipant&    participant = _listParticipant[static_cast<size_t>( player )];
        const FishingRivalDef& rival       = getRivalDef( player );
        participant._phase                 = FishingPhase::Charging;
        participant._charge                = 0.0f;
        participant._botCastPower          = MathUtil::saturate( rival._castPower + _random.nextRange( -rival._castError, rival._castError ) );
    }

    void FishingMatch::castLine( int32 player )
    {
        FishingParticipant&   participant = _listParticipant[static_cast<size_t>( player )];
        const float32         distance    = getCastPower( player ) * _pCatalog->getRod()._castDistance;
        const int32           zone        = _pCatalog->findZoneIndex( distance );
        const FishingZoneDef& zoneDef     = _pCatalog->getZones()[static_cast<size_t>( zone )];
        participant._phase                = FishingPhase::Waiting;
        participant._zone                 = zone;
        participant._lineLength           = distance + zoneDef._depth;
        participant._bite.start( Duration::fromSeconds( _random.nextRange( zoneDef._minBiteDelay.toSecondsFloat32(), zoneDef._maxBiteDelay.toSecondsFloat32() ) ) );
        _eventBuffer.push( FishingEvent{ player, 0, FishingEventType::Cast } );
    }

    void FishingMatch::updateWaiting( int32 player, bool bPressed )
    {
        FishingParticipant& participant = _listParticipant[static_cast<size_t>( player )];
        const bool          bWasOpen    = participant._bite.isOpen();
        if ( participant._bite.updateWithPress( getStep(), _pCatalog->getRules()._biteWindow, bPressed ) )
        {
            hookFish( player );
            return;
        }
        if ( participant._bite.isActive() == false )
        {
            reelIn( player, FishingEventType::Missed );
            return;
        }
        if ( bWasOpen || participant._bite.isOpen() == false )
            return;
        const FishingRivalDef& rival = getRivalDef( player );
        const float32          error = rival._reactionError.toSecondsFloat32();
        participant._botReactionTimer.start( rival._reactionTime + Duration::fromSeconds( _random.nextRange( -error, error ) ) );
        _eventBuffer.push( FishingEvent{ player, 0, FishingEventType::Bite } );
    }

    void FishingMatch::hookFish( int32 player )
    {
        FishingParticipant&   participant = _listParticipant[static_cast<size_t>( player )];
        const FishingRules&   rules       = _pCatalog->getRules();
        const FishingZoneDef& zone        = _pCatalog->getZones()[static_cast<size_t>( participant._zone )];
        const ItemDef* const  pItem       = FishFragment::pickItem( *_pItemCatalog, rules._season, rules._hour, rules._bRain, _random );
        SW_ASSERT( pItem != nullptr && "initialize 가 낚이는 물고기가 있는지 보았다" );
        const FishFightFragment& fight = *pItem->findFragment<FishFightFragment>();
        const float32            size  = _random.nextRange( zone._minSize, zone._maxSize );
        participant._phase             = FishingPhase::Fighting;
        participant._fish              = pItem->_id;
        participant._gram              = MathUtil::roundToInt<int32>( MathUtil::lerp( static_cast<float32>( fight._minGram ), static_cast<float32>( fight._maxGram ), size ) );
        participant._tension           = _pCatalog->getRod()._hookTension;
        participant._staminaTimer.start( fight._stamina );
        participant._slackTimer.start( _pCatalog->getRod()._slackTime );
        _eventBuffer.push( FishingEvent{ player, participant._gram, FishingEventType::Hooked } );
    }

    void FishingMatch::updateFight( int32 player )
    {
        FishingParticipant&      participant = _listParticipant[static_cast<size_t>( player )];
        const FishingRodDef&     rod         = _pCatalog->getRod();
        const FishFightFragment& fight       = *_pItemCatalog->findFragment<FishFightFragment>( participant._fish );
        const float32            stepSeconds = getStep().count();
        const float32            pull        = fight._strength * MathUtil::lerp( 1.0f, rod._tiredPull, participant._staminaTimer.getProgress( fight._stamina ) );
        if ( participant._bHeld == SW_TRUE )
        {
            participant._staminaTimer.update( getStep() );
            participant._tension += pull * stepSeconds;
            participant._lineLength -= rod._reelSpeed * stepSeconds;
        }
        else
        {
            const float32 fullLine  = rod._castDistance + _pCatalog->getZones()[static_cast<size_t>( participant._zone )]._depth;
            participant._tension    = MathUtil::max( 0.0f, participant._tension - rod._easeRate * stepSeconds );
            participant._lineLength = MathUtil::min( fullLine, participant._lineLength + rod._runSpeed * pull * stepSeconds );
        }
        if ( participant._tension >= 1.0f )
        {
            reelIn( player, FishingEventType::Snapped );
            return;
        }
        if ( participant._lineLength <= 0.0f )
        {
            ++participant._catchCount;
            _match.addScore( player, participant._gram );
            reelIn( player, FishingEventType::Landed );
            return;
        }
        if ( participant._tension > rod._slackTension )
            participant._slackTimer.start( rod._slackTime );
        else if ( participant._slackTimer.update( getStep() ) )
            reelIn( player, FishingEventType::Escaped );
    }

    void FishingMatch::reelIn( int32 player, FishingEventType reason )
    {
        FishingParticipant& participant = _listParticipant[static_cast<size_t>( player )];
        _eventBuffer.push( FishingEvent{ player, participant._gram, reason } );
        participant._phase      = FishingPhase::Idle;
        participant._fish       = hashed_string{};
        participant._gram       = 0;
        participant._tension    = 0.0f;
        participant._lineLength = 0.0f;
        participant._recastTimer.start( _pCatalog->getRules()._recastDelay );
    }

    void FishingMatch::serializeState( StateIO& io )
    {
        const size_t participantCount = _listParticipant.size(); // `initialize` 가 카탈로그의 상대 수로 정했다
        io.reflected( *this );
        if ( io.isWriting() || io.isOk() == false )
            return;
        _eventBuffer.clear();
        if ( io.validate( _listParticipant.size() == participantCount && static_cast<size_t>( _match.getTeamCount() ) == participantCount ) == false )
            return;
        for ( const FishingParticipant& participant : _listParticipant )
        {
            const bool bFightKnown = participant._phase != FishingPhase::Fighting || _pItemCatalog->findFragment<FishFightFragment>( participant._fish ) != nullptr;
            const bool bBiteWaits  = participant._bite.isActive() == ( participant._phase == FishingPhase::Waiting );
            const bool bZoneKnown  = VectorUtil::isValidIndex( _pCatalog->getZones(), participant._zone );
            const bool bValid      = bFightKnown && bBiteWaits && bZoneKnown;
            if ( io.validate( bValid ) == false )
                return;
        }
    }
} // namespace sw
