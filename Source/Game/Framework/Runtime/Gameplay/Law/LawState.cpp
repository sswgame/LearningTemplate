#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Law/LawState.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/SerializePostReadEntry.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawCatalog.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    LawPerceptionSight::LawPerceptionSight( const AIPerceptionSettings& settings, const NavGrid* pGrid )
        : _perception{}
        , _pGrid{ pGrid }
    {
        _perception.setSettings( settings );
    }

    bool LawPerceptionSight::canWitnessSee( const LawWitness& witness, const float3& crimePosition ) const
    {
        return _perception.canSee( witness._position, witness._forward, crimePosition, _pGrid, false );
    }

    SW_SERIALIZE_POST_READ( sw::LawState, LawState, &LawState::discardEventsAfterRead );

    LawState::LawState( const LawCatalog& catalog )
        : _eventBuffer{}
        , _pCatalog{ &catalog }
    {
        _incidentIDAllocator.restore( 1 );
    }

    void LawState::validateRead( ValidationContext& context ) const
    {
        // 칸마다의 범위는 `PROPERTY( Min · Max )` 가 지킨다. 여기서는 카탈로그 · 칸 사이만 본다
        for ( const RegionRecord& record : _listRecord )
        {
            const LawRegionDef* pRegion = _pCatalog->findRegion( record._regionID );
            if ( pRegion == nullptr || record._wantedLevel > pRegion->_maxWanted )
                context.addError( "law record names an unknown region or is above its wanted cap" );
        }
        if ( VectorUtil::findDuplicateBy<&RegionRecord::_regionID>( _listRecord ) != nullptr ) // 찾기는 앞의 것만 돌려주어 뒤의 것은 조회되지 않은 채 식는다
            context.addError( "law has two records for one region" );
        for ( const PendingReport& report : _listPending )
        {
            if ( _pCatalog->findCrime( report._crimeID ) == nullptr || _pCatalog->findRegion( report._regionID ) == nullptr )
                context.addError( "pending report names an unknown crime or region" );
            // 앞으로 붙일 번호와 같은 대기는 새 사건과 한 사건으로 묶여 함께 지워진다
            if ( report._incidentID == 0 || report._incidentID >= _incidentIDAllocator.getNextValue() )
                context.addError( "pending report incident is outside the issued numbers" );
        }
    }

    void LawState::discardEventsAfterRead( void* pLaw )
    {
        static_cast<LawState*>( pLaw )->_eventBuffer.clear();
    }

    uint32 LawState::commitCrime( const hashed_string& crimeID, const hashed_string& regionID, const float3& position,
                                  const vector<LawWitness>& listCandidate, const ILawWitnessSight& sight, bool bMasked, bool* pOutWitnessed )
    {
        if ( pOutWitnessed != nullptr )
            *pOutWitnessed = false;
        if ( isPunishable( crimeID, regionID ) == false )
            return 0;
        const LawCrimeDef* pCrime     = _pCatalog->findCrime( crimeID );
        const uint32       incidentID = _incidentIDAllocator.allocate();
        bool               bWitnessed = false;
        for ( const LawWitness& witness : listCandidate )
        {
            if ( sight.canWitnessSee( witness, position ) == false )
                continue;
            bWitnessed = true;
            if ( pOutWitnessed != nullptr )
                *pOutWitnessed = true;
            PendingReport report;
            report._crimeID    = crimeID;
            report._regionID   = regionID;
            report._witnessID  = witness._id;
            report._incidentID = incidentID;
            report._remaining.start( witness._bLawman != SW_FALSE ? Duration::zero() : pCrime->_reportTime );
            report._bMasked = bMasked ? SW_TRUE : SW_FALSE;
            if ( witness._bLawman != SW_FALSE )
            {
                // 보안관은 그 자리에서 신고한다. 같은 사건의 다른 신고 대기는 필요 없다.
                applyReport( report );
                discardIncident( incidentID );
                return incidentID;
            }
            _listPending.push_back( report );
            pushEvent( LawEvent::Kind::Witnessed, regionID, 0, incidentID, crimeID, witness._id );
        }
        if ( bWitnessed == false )
            pushEvent( LawEvent::Kind::Unwitnessed, regionID, 0, incidentID, crimeID );
        return incidentID;
    }

    uint32 LawState::reportCrime( const hashed_string& crimeID, const hashed_string& regionID )
    {
        if ( isPunishable( crimeID, regionID ) == false )
            return 0;
        PendingReport report;
        report._crimeID    = crimeID;
        report._regionID   = regionID;
        report._incidentID = _incidentIDAllocator.allocate();
        applyReport( report );
        return report._incidentID;
    }

    bool LawState::isPunishable( const hashed_string& crimeID, const hashed_string& regionID ) const
    {
        const LawRegionDef* pRegion = _pCatalog->findRegion( regionID );
        return pRegion != nullptr && _pCatalog->findCrime( crimeID ) != nullptr && VectorUtil::contains( pRegion->_listIgnoredCrime, crimeID ) == false;
    }

    bool LawState::silenceWitness( uint64 witnessID )
    {
        const vector<PendingReport> listRemoved = VectorUtil::extractIf( _listPending, [witnessID]( const PendingReport& report )
        { return report._witnessID == witnessID; } );
        // 사건의 마지막 남은 신고가 빠질 때 한 번 알린다 — 뒤에서부터 보며, 남은 신고도 같은 증인의 앞선 신고도 없는 것만 센다.
        for ( size_t index = listRemoved.size(); index > 0; --index )
        {
            const PendingReport& report = listRemoved[index - 1];
            if ( VectorUtil::containsBy<&PendingReport::_incidentID>( _listPending, report._incidentID ) )
                continue;
            const bool bEarlierOfIncident = std::any_of( listRemoved.begin(), listRemoved.begin() + static_cast<ptrdiff_t>( index - 1 ), [&report]( const PendingReport& earlier )
            { return earlier._incidentID == report._incidentID; } );
            if ( bEarlierOfIncident == false )
                pushEvent( LawEvent::Kind::ReportPrevented, report._regionID, 0, report._incidentID, report._crimeID, witnessID );
        }
        return listRemoved.empty() == false;
    }

    void LawState::discardIncident( uint32 incidentID )
    {
        (void)VectorUtil::removeIf( _listPending, [incidentID]( const PendingReport& pending )
        { return pending._incidentID == incidentID; } );
    }

    void LawState::setSeenByLaw( const hashed_string& regionID, bool bSeen )
    {
        // 모르는 지역의 기록을 만들면 쓴 상태를 `readState` 가 통째로 거절한다 — 세이브 하나가 이름 하나에 막힌다
        if ( _pCatalog->findRegion( regionID ) == nullptr )
            return;
        RegionRecord& record = getOrCreateRecord( regionID );
        record._bSeenByLaw   = bSeen ? SW_TRUE : SW_FALSE;
        if ( bSeen )
            record._unseenCycle.reset();
    }

    void LawState::updateSeenByLaw( const hashed_string& regionID, const float3& position, const vector<LawWitness>& listCandidate,
                                    const ILawWitnessSight& sight )
    {
        const LawPursuitDef* const pPursuit = findPursuit( regionID );
        if ( pPursuit == nullptr )
        {
            setSeenByLaw( regionID, false );
            return;
        }
        vector<const LawWitness*> listLawman;
        for ( const LawWitness& witness : listCandidate )
        {
            if ( witness._bLawman != SW_FALSE )
                listLawman.push_back( &witness );
        }
        // 번호 순으로 고르면 멀리 선 순찰이 자리를 차지해, 새로 보낸 보안관이 눈앞에 있어도 보지 못한 것이 된다
        VectorUtil::sort( listLawman, [&position]( const LawWitness* pLhs, const LawWitness* pRhs )
        {
            const float32 lhsDistance = float3::getDistanceSquared( pLhs->_position, position );
            const float32 rhsDistance = float3::getDistanceSquared( pRhs->_position, position );
            return lhsDistance != rhsDistance ? lhsDistance < rhsDistance : pLhs->_id < pRhs->_id;
        } );
        bool bSeen = false;
        for ( size_t index = 0; index < listLawman.size() && bSeen == false; ++index )
        {
            if ( static_cast<int32>( index ) >= pPursuit->_lawmen )
                break;
            bSeen = sight.canWitnessSee( *listLawman[index], position );
        }
        setSeenByLaw( regionID, bSeen );
    }

    void LawState::update( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        if ( deltaTime <= 0.0f )
            return;
        // 먼저 도착한 목격자가 신고하면 같은 사건의 나머지는 지운다. 넣은 순서대로 확인하므로 결과가 항상 같다.
        for ( PendingReport& report : _listPending )
        {
            report._remaining.update( frameTime );
        }
        for ( size_t index = 0; index < _listPending.size(); )
        {
            if ( _listPending[index]._remaining.isActive() )
            {
                ++index;
                continue;
            }
            const PendingReport report = _listPending[index];
            applyReport( report );
            discardIncident( report._incidentID );
            index = 0;
        }

        for ( RegionRecord& record : _listRecord )
        {
            if ( record._wantedLevel <= 0 || record._bSeenByLaw != SW_FALSE )
                continue;
            const LawRegionDef*  pRegion       = _pCatalog->findRegion( record._regionID );
            const LawPursuitDef* pPursuit      = _pCatalog->findPursuit( record._wantedLevel );
            const bool           bPricedHunter = pPursuit != nullptr && pPursuit->_bBountyHunter && record._bounty > 0;
            if ( pRegion == nullptr || bPricedHunter )
                continue; // 현상금 사냥꾼은 받을 현상금이 남은 동안 숨어도 따라온다 — 식지 않고 현상금을 내야 풀린다
            const float32 scale = _bDisguised != SW_FALSE ? pRegion->_disguiseScale : 1.0f;
            // 식는 시간은 카탈로그가 0.1 초 이상으로 지킨다(`PROPERTY( Min = 0.1 )`)
            record._unseenCycle.add( deltaTime * scale / pRegion->_wantedCooldown.toSecondsFloat32() );
            while ( record._wantedLevel > 0 && record._unseenCycle.takeOne() )
            {
                setWantedLevel( record, record._wantedLevel - 1 );
                pushEvent( LawEvent::Kind::WantedLowered, record._regionID, record._wantedLevel );
            }
            if ( record._wantedLevel == 0 )
                record._unseenCycle.reset();
        }
    }

    void LawState::advanceDay()
    {
        for ( RegionRecord& record : _listRecord )
        {
            const LawRegionDef* pRegion = _pCatalog->findRegion( record._regionID );
            if ( pRegion != nullptr )
                record._bounty = MathUtil::max( 0, record._bounty - pRegion->_bountyDecayPerDay );
        }
    }

    LawPayResult LawState::payBounty( const hashed_string& regionID, Wallet& inoutWallet )
    {
        if ( _pCatalog->findRegion( regionID ) == nullptr )
            return LawPayResult::UnknownRegion;
        RegionRecord* pRecord = findRecordMutable( regionID );
        if ( pRecord == nullptr || pRecord->_bounty <= 0 )
            return LawPayResult::NoBounty;
        const LawPursuitDef* pPursuit      = _pCatalog->findPursuit( pRecord->_wantedLevel );
        const bool           bBountyHunter = pPursuit != nullptr && pPursuit->_bBountyHunter;
        if ( pRecord->_wantedLevel > 0 && bBountyHunter == false )
            return LawPayResult::ActivelyWanted;
        const int32 bounty = pRecord->_bounty;
        if ( inoutWallet.trySpend( _pCatalog->getCurrency(), bounty ) == false )
            return LawPayResult::NotEnoughMoney;
        pRecord->_bounty = 0;
        pushEvent( LawEvent::Kind::BountyPaid, regionID, bounty );
        if ( bBountyHunter )
        {
            // 사냥꾼은 현상금을 받으면 물러난다(숨어서는 식지 않으므로 이것이 푸는 길이다).
            setWantedLevel( *pRecord, 0 );
            pRecord->_unseenCycle.reset();
            pushEvent( LawEvent::Kind::WantedLowered, regionID, 0 );
        }
        return LawPayResult::Ok;
    }

    void LawState::clearRecord( const hashed_string& regionID )
    {
        (void)VectorUtil::removeIf( _listPending, [&regionID]( const PendingReport& pending )
        { return pending._regionID == regionID; } );
        RegionRecord* pRecord = findRecordMutable( regionID );
        if ( pRecord == nullptr )
            return;
        pRecord->_bounty = 0;
        pRecord->_unseenCycle.reset();
        if ( pRecord->_wantedLevel > 0 )
        {
            setWantedLevel( *pRecord, 0 );
            pushEvent( LawEvent::Kind::WantedLowered, regionID, 0 );
        }
    }

    int32 LawState::getBounty( const hashed_string& regionID ) const
    {
        const RegionRecord* pRecord = findRecord( regionID );
        return pRecord != nullptr ? pRecord->_bounty : 0;
    }

    int32 LawState::getWantedLevel( const hashed_string& regionID ) const
    {
        const RegionRecord* pRecord = findRecord( regionID );
        return pRecord != nullptr ? pRecord->_wantedLevel : 0;
    }

    bool LawState::isSeenByLaw( const hashed_string& regionID ) const
    {
        const RegionRecord* pRecord = findRecord( regionID );
        return pRecord != nullptr && pRecord->_bSeenByLaw != SW_FALSE;
    }

    const LawPursuitDef* LawState::findPursuit( const hashed_string& regionID ) const
    {
        return _pCatalog->findPursuit( getWantedLevel( regionID ) );
    }

    void LawState::pollEvents( vector<LawEvent>& outListEvent )
    {
        _eventBuffer.takeAll( outListEvent );
    }

    void LawState::remapObjectIDs( const StateIO& io )
    {
        for ( PendingReport& report : _listPending )
        {
            io.remapObjectID( report._witnessID );
        }
    }

    void LawState::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 지역 기록 · 신고 대기 · 다음 사건 번호 · 변장. 카탈로그 검사는 `validateRead`, 알림 비우기는 `discardEventsAfterRead` 가 한다
        if ( io.isOk() )
            remapObjectIDs( io );
    }

    LawState::RegionRecord* LawState::findRecordMutable( const hashed_string& regionID )
    {
        return VectorUtil::findBy<&RegionRecord::_regionID>( _listRecord, regionID );
    }

    const LawState::RegionRecord* LawState::findRecord( const hashed_string& regionID ) const
    {
        return VectorUtil::findBy<&RegionRecord::_regionID>( _listRecord, regionID );
    }

    LawState::RegionRecord& LawState::getOrCreateRecord( const hashed_string& regionID )
    {
        RegionRecord* pRecord = findRecordMutable( regionID );
        if ( pRecord != nullptr )
            return *pRecord;
        RegionRecord record;
        record._regionID = regionID;
        _listRecord.push_back( record );
        return _listRecord.back();
    }

    void LawState::applyReport( const PendingReport& report )
    {
        const LawCrimeDef*  pCrime  = _pCatalog->findCrime( report._crimeID );
        const LawRegionDef* pRegion = _pCatalog->findRegion( report._regionID );
        if ( pCrime == nullptr || pRegion == nullptr )
            return;
        RegionRecord& record = getOrCreateRecord( report._regionID );
        const float32 scale  = report._bMasked != SW_FALSE ? pRegion->_maskedBountyScale : 1.0f;
        record._bounty += MathUtil::roundToInt<int32>( static_cast<float32>( pCrime->_bounty ) * scale );
        record._unseenCycle.reset();
        _bDisguised = SW_FALSE; // 새로 신고된 모습이므로 갈아입은 옷도 이제 알려졌다
        pushEvent( LawEvent::Kind::Reported, report._regionID, record._bounty, report._incidentID, report._crimeID, report._witnessID );
        const int32 raisedLevel = MathUtil::min( pRegion->_maxWanted, record._wantedLevel + pCrime->_wanted );
        if ( raisedLevel > record._wantedLevel ) // 상한에서는 오르지 않는다 — 오른 것처럼 알리지 않는다
        {
            setWantedLevel( record, raisedLevel );
            pushEvent( LawEvent::Kind::WantedRaised, report._regionID, record._wantedLevel, report._incidentID, report._crimeID );
        }
    }

    void LawState::setWantedLevel( RegionRecord& record, int32 wantedLevel )
    {
        const LawPursuitDef* pBefore = _pCatalog->findPursuit( record._wantedLevel );
        record._wantedLevel          = MathUtil::max( 0, wantedLevel );
        if ( _pCatalog->findPursuit( record._wantedLevel ) != pBefore )
            pushEvent( LawEvent::Kind::PursuitChanged, record._regionID, record._wantedLevel );
    }

    void LawState::pushEvent( LawEvent::Kind kind, const hashed_string& regionID, int32 value, uint32 incidentID, const hashed_string& crimeID,
                              uint64 witnessID )
    {
        LawEvent event;
        event._kind       = kind;
        event._regionID   = regionID;
        event._value      = value;
        event._incidentID = incidentID;
        event._crimeID    = crimeID;
        event._witnessID  = witnessID;
        _eventBuffer.push( event );
    }
} // namespace sw
