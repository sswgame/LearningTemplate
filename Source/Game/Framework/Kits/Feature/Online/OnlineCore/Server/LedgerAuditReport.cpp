#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/LedgerAuditReport.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/map.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Runtime/Online/Ledger/LedgerTypes.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/Ledger.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"

namespace sw
{
    namespace
    {
        struct LedgerAuditInternal
        {
            static constexpr int32 kPageSize = 256;

            static LedgerAssetAudit& getOrCreate( map<LedgerAssetID, LedgerAssetAudit>& inoutMapAsset, const LedgerAssetID& assetID )
            {
                LedgerAssetAudit& audit = inoutMapAsset[assetID];
                audit._assetID          = assetID;
                return audit;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool LedgerAuditReport::isBalanced() const
    {
        if ( _negativeEscrowCount != 0 || _unreadableRecordCount != 0 )
            return false;
        for ( const LedgerAssetAudit& asset : _listAsset )
        {
            if ( asset.isBalanced() == false )
                return false;
        }
        return true;
    }

    const LedgerAssetAudit* LedgerAuditReport::findAsset( const LedgerAssetID& assetID ) const
    {
        return VectorUtil::findBy<&LedgerAssetAudit::_assetID>( _listAsset, assetID );
    }

    ServiceStoreResult LedgerAuditReport::computeReport( IServiceStoreConnection& connection, LedgerAuditReport& outReport )
    {
        outReport = LedgerAuditReport{};
        map<LedgerAssetID, LedgerAssetAudit> mapAsset;

        // 공급 = 이월(보존 쓸기가 지운 분개의 합) + 남은 분개
        map<LedgerAssetID, LedgerSupplyStats> mapSupply;
        const ServiceStoreResult              carried = Ledger::addCarriedSupply( connection, mapSupply, outReport._unreadableRecordCount );
        if ( carried != ServiceStoreResult::Ok )
            return carried;

        string cursor;
        while ( true )
        {
            vector<ServiceRecord>    listRecord;
            const ServiceStoreResult listed = ServiceRecordReader::readPage( connection, Ledger::getJournalTable(), "", cursor, LedgerAuditInternal::kPageSize, SortOrder::Ascending, listRecord )._result;
            if ( listed != ServiceStoreResult::Ok )
                return listed;
            for ( const ServiceRecord& record : listRecord )
            {
                LedgerJournalEntry       entry;
                const ServiceStoreResult found = Ledger::findJournal( connection, record._key, entry ); // 해독을 한 곳에 둔다(읽기 한 번 더 — 검사 작업이라 괜찮다)
                if ( found != ServiceStoreResult::Ok )
                {
                    ++outReport._unreadableRecordCount;
                    continue;
                }
                ++outReport._journalCount;
                Ledger::addSupply( entry, mapSupply );
            }
            if ( static_cast<int32>( listRecord.size() ) < LedgerAuditInternal::kPageSize )
                break;
            cursor = listRecord.back()._key;
        }

        for ( const auto& [assetID, supply] : mapSupply )
        {
            LedgerAssetAudit& audit = LedgerAuditInternal::getOrCreate( mapAsset, assetID );
            audit._issued += supply._issued;
            audit._burned += supply._burned;
        }

        cursor.clear();
        while ( true )
        {
            vector<ServiceRecord>    listRecord;
            const ServiceStoreResult listed = ServiceRecordReader::readPage( connection, Ledger::getBalanceTable(), "", cursor, LedgerAuditInternal::kPageSize, SortOrder::Ascending, listRecord )._result;
            if ( listed != ServiceStoreResult::Ok )
                return listed;
            for ( const ServiceRecord& record : listRecord )
            {
                const size_t                  slash   = record._key.rfind( '/' );
                const optional<LedgerAssetID> assetID = slash == string::npos ? nullopt : LedgerAssetID::tryParse( string_view( record._key ).substr( slash + 1 ) );
                int64                         amount  = 0;
                if ( assetID.has_value() == false || Ledger::decodeBalanceRecord( record, amount ) == false )
                {
                    ++outReport._unreadableRecordCount;
                    continue;
                }
                if ( amount < 0 )
                {
                    const bool bAccount = StringUtil::startsWith( record._key, "acct/" );
                    if ( bAccount )
                        ++outReport._debtBalanceCount;
                    else
                        ++outReport._negativeEscrowCount;
                }
                LedgerAuditInternal::getOrCreate( mapAsset, *assetID )._held += amount;
            }
            if ( static_cast<int32>( listRecord.size() ) < LedgerAuditInternal::kPageSize )
                break;
            cursor = listRecord.back()._key;
        }

        outReport._listAsset.reserve( mapAsset.size() );
        for ( auto& [assetID, audit] : mapAsset )
        {
            outReport._listAsset.push_back( std::move( audit ) );
        }
        return ServiceStoreResult::Ok;
    }
} // namespace sw
