#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Law/CustodyState.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawState.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    CustodyState::CustodyState( const LawCatalog& catalog )
        : _pCatalog{ &catalog }
    {
    }

    void CustodyState::validateRead( ValidationContext& context ) const
    {
        for ( const CustodyRecord& record : _listRecord )
        {
            if ( _pCatalog->findRegion( record._regionID ) == nullptr || record._stage == CustodyPhase::Free )
                context.addError( "custody record names an unknown region or holds no one" );
        }
        if ( VectorUtil::findDuplicateBy<&CustodyRecord::_prisonerID>( _listRecord ) != nullptr )
            context.addError( "custody has two records for one prisoner" );
    }

    int32 CustodyState::arrest( uint64 prisonerID, const hashed_string& regionID, LawState& inoutLaw )
    {
        const LawRegionDef* pRegion = _pCatalog->findRegion( regionID );
        const int32         bounty  = inoutLaw.getBounty( regionID );
        const bool          bNoCase = pRegion == nullptr || bounty <= 0;
        if ( bNoCase || findRecord( prisonerID ) != nullptr )
            return 0;
        CustodyRecord record;
        record._prisonerID   = prisonerID;
        record._regionID     = regionID;
        record._sentenceDays = MathUtil::min( pRegion->_maxJailDays, ( bounty + pRegion->_bountyPerJailDay - 1 ) / pRegion->_bountyPerJailDay );
        _listRecord.push_back( record );
        inoutLaw.clearRecord( regionID );
        return record._sentenceDays;
    }

    bool CustodyState::capture( uint64 prisonerID, const hashed_string& regionID )
    {
        if ( _pCatalog->findRegion( regionID ) == nullptr || findRecord( prisonerID ) != nullptr )
            return false;
        CustodyRecord record;
        record._prisonerID = prisonerID;
        record._regionID   = regionID;
        record._stage      = CustodyPhase::Jailed;
        _listRecord.push_back( record );
        return true;
    }

    bool CustodyState::imprison( uint64 prisonerID )
    {
        CustodyRecord* pRecord = findRecordMutable( prisonerID );
        if ( pRecord == nullptr || pRecord->_stage != CustodyPhase::Arrested )
            return false;
        pRecord->_stage = CustodyPhase::Jailed;
        return true;
    }

    int32 CustodyState::serveDays( uint64 prisonerID, int32 days )
    {
        CustodyRecord* pRecord    = findRecordMutable( prisonerID );
        const bool     bNotJailed = pRecord == nullptr || pRecord->_stage != CustodyPhase::Jailed;
        const bool     bNoTime    = bNotJailed || pRecord->_sentenceDays == 0;
        if ( bNoTime || days <= 0 )
            return getRemainingDays( prisonerID );
        pRecord->_servedDays += MathUtil::min( days, pRecord->_sentenceDays - pRecord->_servedDays );
        const int32 remaining = pRecord->_sentenceDays - pRecord->_servedDays;
        if ( remaining == 0 )
            (void)release( prisonerID );
        return remaining;
    }

    CustodyBailResult CustodyState::payBail( uint64 prisonerID, Wallet& inoutWallet )
    {
        const CustodyRecord* pRecord = findRecord( prisonerID );
        if ( pRecord == nullptr || pRecord->_stage != CustodyPhase::Jailed )
            return CustodyBailResult::NotJailed;
        const int32 bail = computeBail( prisonerID );
        if ( bail <= 0 )
            return CustodyBailResult::NoBail;
        if ( inoutWallet.trySpend( _pCatalog->getCurrency(), bail ) == false )
            return CustodyBailResult::NotEnoughMoney;
        (void)release( prisonerID );
        return CustodyBailResult::Ok;
    }

    bool CustodyState::escape( uint64 prisonerID, LawState& inoutLaw )
    {
        const CustodyRecord* pRecord = findRecord( prisonerID );
        if ( pRecord == nullptr )
            return false;
        const hashed_string       regionID = pRecord->_regionID;
        const LawRegionDef* const pRegion  = _pCatalog->findRegion( regionID );
        (void)release( prisonerID );
        if ( pRegion != nullptr && pRegion->_escapeCrime.empty() == false )
            (void)inoutLaw.reportCrime( pRegion->_escapeCrime, regionID );
        return true;
    }

    bool CustodyState::release( uint64 prisonerID )
    {
        return VectorUtil::removeIf( _listRecord, [prisonerID]( const CustodyRecord& record )
        { return record._prisonerID == prisonerID; } ) != 0;
    }

    CustodyPhase CustodyState::findStage( uint64 prisonerID ) const
    {
        const CustodyRecord* pRecord = findRecord( prisonerID );
        return pRecord != nullptr ? pRecord->_stage : CustodyPhase::Free;
    }

    int32 CustodyState::getRemainingDays( uint64 prisonerID ) const
    {
        const CustodyRecord* pRecord = findRecord( prisonerID );
        return pRecord != nullptr ? pRecord->_sentenceDays - MathUtil::min( pRecord->_servedDays, pRecord->_sentenceDays ) : 0;
    }

    int32 CustodyState::computeBail( uint64 prisonerID ) const
    {
        const CustodyRecord* pRecord = findRecord( prisonerID );
        const LawRegionDef*  pRegion = pRecord != nullptr ? _pCatalog->findRegion( pRecord->_regionID ) : nullptr;
        if ( pRegion == nullptr )
            return 0;
        return MathUtil::roundToInt<int32>( static_cast<float32>( getRemainingDays( prisonerID ) * pRegion->_bountyPerJailDay ) * pRegion->_bailScale );
    }

    void CustodyState::transferBelongings( Inventory& inoutFrom, Inventory& inoutTo )
    {
        for ( int32 slot = 0; slot < inoutFrom.getSlotCount(); ++slot )
        {
            if ( inoutFrom.getSlot( slot ).isServerItem() )
                continue; // 압수 보관함은 원장 밖이라, 옮기면 다음 지갑 반영이 되살린다
            const InventorySlot taken = inoutFrom.takeFromSlot( slot, inoutFrom.getSlot( slot )._count );
            if ( taken.isEmpty() == false )
                inoutTo.addStackOrOverflow( taken );
        }
    }

    void CustodyState::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 카탈로그 검사는 `validateRead` 가 한다
        if ( io.isOk() == false )
            return;
        for ( CustodyRecord& record : _listRecord )
        {
            io.remapObjectID( record._prisonerID );
        }
        // 표에 짝이 없는 상대는 0 이 된다. 남겨 두면 둘째부터 같은 상대로 겹쳐 다음 저장본을 `validateRead` 가 거절한다
        if ( io.isReading() )
        {
            (void)VectorUtil::removeIf( _listRecord, []( const CustodyRecord& record )
            { return record._prisonerID == 0; } );
        }
    }

    CustodyRecord* CustodyState::findRecordMutable( uint64 prisonerID )
    {
        return VectorUtil::findBy<&CustodyRecord::_prisonerID>( _listRecord, prisonerID );
    }

    const CustodyRecord* CustodyState::findRecord( uint64 prisonerID ) const
    {
        return VectorUtil::findBy<&CustodyRecord::_prisonerID>( _listRecord, prisonerID );
    }
} // namespace sw
