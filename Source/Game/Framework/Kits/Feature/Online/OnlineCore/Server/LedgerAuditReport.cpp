#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/LedgerAuditReport.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/map.h"

#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"

namespace sw
{
    namespace
    {
        struct LedgerAuditReportInternal
        {
            static constexpr int32 kPageSize = 256;

            static LedgerAuditReport::AssetAudit& getOrCreate( map<LedgerAssetID, LedgerAuditReport::AssetAudit>& inoutMapAsset, const LedgerAssetID& assetID )
            {
                LedgerAuditReport::AssetAudit& audit = inoutMapAsset[assetID];
                audit._assetID                       = assetID;
                return audit;
            }

            /**
             * @brief 보유자 @p holder 의 잔액 @p amount 가 음수면 빚 또는 음수 맡김으로 셉니다.
             * @return 잔액 레코드를 두지 않는 종류(발행 · 소각)면 false 입니다. 부르는 쪽이 읽지 못한 레코드로 센다.
             */
            [[nodiscard]] static bool countNegative( const LedgerHolder& holder, int64 amount, LedgerAuditReport& inoutReport )
            {
                if ( holder.isSystem() )
                    return false;
                int32& count = holder.allowsDebt() ? inoutReport._debtBalanceCount : inoutReport._negativeEscrowCount;
                count += amount < 0 ? 1 : 0;
                return true;
            }
        };
    } // namespace

    bool LedgerAuditReport::isBalanced() const
    {
        if ( _negativeEscrowCount != 0 || _unreadableRecordCount != 0 )
            return false;
        for ( const AssetAudit& asset : _listAsset )
        {
            if ( asset.isBalanced() == false )
                return false;
        }
        return true;
    }

    const LedgerAuditReport::AssetAudit* LedgerAuditReport::findAsset( const LedgerAssetID& assetID ) const
    {
        return VectorUtil::findBy<&AssetAudit::_assetID>( _listAsset, assetID );
    }

    ServiceStoreResult LedgerAuditReport::computeReport( IServiceStoreConnection& connection, LedgerAuditReport& outReport )
    {
        outReport = LedgerAuditReport{};
        map<LedgerAssetID, AssetAudit> mapAsset;

        // 공급 = 이월(보존 쓸기가 지운 분개의 합) + 남은 분개
        map<LedgerAssetID, LedgerStore::SupplyStats> mapSupply;
        const ServiceStoreResult                     carried = LedgerStore::addCarriedSupply( connection, mapSupply, outReport._unreadableRecordCount );
        if ( carried != ServiceStoreResult::Ok )
            return carried;

        const ServiceStoreResult journalRead = ServiceRecordReader::visitAll( connection, LedgerStore::getJournalTable(), "", LedgerAuditReportInternal::kPageSize,
                                                                              [&]( const ServiceRecord& record )
        {
            LedgerJournalEntry entry;
            if ( LedgerStore::decodeJournalRecord( record, entry ) == false )
            {
                ++outReport._unreadableRecordCount;
                return true;
            }
            ++outReport._journalCount;
            LedgerStore::addSupply( entry, mapSupply );
            return true;
        } );
        if ( journalRead != ServiceStoreResult::Ok )
            return journalRead;

        for ( const auto& [assetID, supply] : mapSupply )
        {
            AssetAudit& audit = LedgerAuditReportInternal::getOrCreate( mapAsset, assetID );
            audit._issued += supply._issued;
            audit._burned += supply._burned;
        }

        const ServiceStoreResult balanceRead = ServiceRecordReader::visitAll( connection, LedgerStore::getBalanceTable(), "", LedgerAuditReportInternal::kPageSize,
                                                                              [&]( const ServiceRecord& record )
        {
            LedgerHolder  holder;
            LedgerAssetID assetID;
            int64         amount   = 0;
            const bool    bDecoded = LedgerStore::parseBalanceKey( record._key, holder, assetID ) && LedgerStore::decodeBalanceRecord( record, amount );
            if ( bDecoded == false || LedgerAuditReportInternal::countNegative( holder, amount, outReport ) == false )
            {
                ++outReport._unreadableRecordCount;
                return true;
            }
            LedgerAuditReportInternal::getOrCreate( mapAsset, assetID )._held += amount;
            return true;
        } );
        if ( balanceRead != ServiceStoreResult::Ok )
            return balanceRead;

        outReport._listAsset.reserve( mapAsset.size() );
        for ( auto& [assetID, audit] : mapAsset )
        {
            outReport._listAsset.push_back( std::move( audit ) );
        }
        return ServiceStoreResult::Ok;
    }
} // namespace sw
