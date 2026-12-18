#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/LedgerAuditReport.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/map.h"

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

            /**
             * @brief 보유자 종류 @p kind 의 잔액 @p amount 가 음수면 빚 또는 음수 맡김으로 셉니다.
             * @return 잔액 레코드를 두지 않는 종류(발행 · 소각)거나 모르는 종류면 false 입니다. 부르는 쪽이 읽지 못한 레코드로 센다.
             */
            [[nodiscard]] static bool countNegative( LedgerHolderKind kind, int64 amount, LedgerAuditReport& inoutReport )
            {
                switch ( kind )
                {
                    case LedgerHolderKind::Account:
                    {
                        inoutReport._debtBalanceCount += amount < 0 ? 1 : 0;
                        return true;
                    }
                    case LedgerHolderKind::Escrow:
                    {
                        inoutReport._negativeEscrowCount += amount < 0 ? 1 : 0;
                        return true;
                    }
                    case LedgerHolderKind::Mint:
                    case LedgerHolderKind::Sink:
                    case LedgerHolderKind::Count:
                    {
                        break;
                    }
                }
                return false;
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

        const ServiceStoreResult journalRead = ServiceRecordReader::visitAll( connection, Ledger::getJournalTable(), "", LedgerAuditInternal::kPageSize,
                                                                              [&]( const ServiceRecord& record )
        {
            LedgerJournalEntry       entry;
            const ServiceStoreResult found = Ledger::findJournal( connection, record._key, entry ); // 해독을 한 곳에 둔다(읽기 한 번 더 — 검사 작업이라 괜찮다)
            if ( found != ServiceStoreResult::Ok )
            {
                ++outReport._unreadableRecordCount;
                return true;
            }
            ++outReport._journalCount;
            Ledger::addSupply( entry, mapSupply );
            return true;
        } );
        if ( journalRead != ServiceStoreResult::Ok )
            return journalRead;

        for ( const auto& [assetID, supply] : mapSupply )
        {
            LedgerAssetAudit& audit = LedgerAuditInternal::getOrCreate( mapAsset, assetID );
            audit._issued += supply._issued;
            audit._burned += supply._burned;
        }

        const ServiceStoreResult balanceRead = ServiceRecordReader::visitAll( connection, Ledger::getBalanceTable(), "", LedgerAuditInternal::kPageSize,
                                                                              [&]( const ServiceRecord& record )
        {
            LedgerHolder  holder;
            LedgerAssetID assetID;
            int64         amount   = 0;
            const bool    bDecoded = Ledger::parseBalanceKey( record._key, holder, assetID ) && Ledger::decodeBalanceRecord( record, amount );
            if ( bDecoded == false || LedgerAuditInternal::countNegative( holder._kind, amount, outReport ) == false )
            {
                ++outReport._unreadableRecordCount;
                return true;
            }
            LedgerAuditInternal::getOrCreate( mapAsset, assetID )._held += amount;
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
