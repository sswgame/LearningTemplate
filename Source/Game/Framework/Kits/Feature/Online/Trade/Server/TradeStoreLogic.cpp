#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Trade/Server/TradeStoreLogic.h"

#include "Core/Hash/RandomMix.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringBuilder.h"

#include "Game/Framework/Kits/Feature/Online/Trade/Server/TradeSessionSettings.h"
#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountBlockList.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerStore.h"
#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanctionStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"
#include "Game/Framework/Runtime/Online/Store/ServiceRecordUnknownFields.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct TradeStoreLogic::SessionRead
    {
        TradeSnapshot _snapshot{};
        uint64        _ownerServerID{ 0 };
        uint64        _version{ 0 };
    };

    /** @brief 정산을 붙인 트랜잭션이 커밋에서 충돌했을 때 분개로 확인하려고 남기는 값입니다. */
    struct TradeStoreLogic::StagedSettlement
    {
        LedgerTransferRequest _request;
        bool                  _bStaged{ false }; ///< 이 시도가 분개를 새로 붙였으면 true 이다(이미 있던 분개를 되풀이한 것이면 false)
    };

    /** @brief 저장소의 거래 레코드입니다. 거래를 맡은 서버와 스냅샷입니다. 다른 빌드가 읽으므로 자기 기술형으로 씁니다(와이어 형식은 `TradeProtocol.h`). */
    REFLECT()
    struct TradeSessionRecord
    {
        REFLECT_BODY();
        PROPERTY()
        TradeSnapshot _snapshot{};
        PROPERTY()
        uint64 _ownerServerID{ 0 };
        /// 이 빌드가 모르는 칸(배포 중 새 빌드가 더한 칸)이다. PROPERTY 가 아니다 — 영속 읽기가 담고 쓰기가 그대로 싣는다(`ServiceRecordUtil`).
        ServiceRecordUnknownFields _unknownProperties{};
    };

    namespace
    {
        /** @brief 서버별 열린 거래(`trade_owner`) 키 `<서버 16진>/<거래 16진>` 입니다. 서버가 죽으면 `<서버>/` 로 열거해 넘겨받는다. */
        constexpr utf8 kTradeOwnerKeyLayout[] = "%x/%x";
        using TradeOwnerKey                   = ServiceKey<kTradeOwnerKeyLayout>;

        /** @brief 거래(`trade_session`) 키 `<거래 16진>` 입니다. 닫힌 거래의 TTL 색인 줄 끝 칸이기도 하다. */
        constexpr utf8 kTradeSessionKeyLayout[] = "%x";
        using TradeSessionKey                   = ServiceKey<kTradeSessionKeyLayout>;

        /** @brief 계정의 열린 거래 링크(`trade_active`) 키 `<계정 16진>` 입니다. */
        constexpr utf8 kTradeActiveKeyLayout[] = "%x";
        using TradeActiveKey                   = ServiceKey<kTradeActiveKeyLayout>;

        struct TradeStoreLogicInternal
        {
            static constexpr uint64 kSettleAuditUnique = 0x5E771Eull; ///< 정산 감사 기록은 거래당 하나이다. 재시도가 둘을 만들지 않게 한다
            static constexpr int32  kRecoverPageSize   = 256;
            /**
             * @brief 정산 트랜잭션의 쓰기 상한입니다. 원장: 잔액(두 계정 × 양쪽 항목 자산) + 장비 개체 레코드(항목마다 하나) + 묘비 조건 2 + 분개 · 분개 TTL 색인 · 내역 2,
             *        거래: 레코드 · TTL 색인 · 활성 2 · 주인, 감사: 줄 · TTL 색인. 원장 상한 64 를 넘으면 정산이 Invalid 로 진다.
             */
            static constexpr int32 kMaxSettleWriteCount = 3 * TradeConstant::kMaxLegsOnWire + 2 + 1 + 1 + 2 + 5 + 2;
            static_assert( kMaxSettleWriteCount <= ServiceTransaction::kMaxWriteCount, "거래 정산 트랜잭션이 쓰기 상한을 넘을 수 있다 - 항목 상한을 줄이거나 쓰기를 나눈다" );

            /** @brief 거래 레코드를 써 @p inoutTransaction 에 넣습니다. 못 쓰면 오류 로그를 남기고 false 이며 아무것도 넣지 않습니다. */
            [[nodiscard]] static bool stageSession( const TradeSnapshot& snapshot, uint64 ownerServerID, uint64 expectedVersion, ServiceTransaction& inoutTransaction )
            {
                const TradeSessionKey sessionKey{ snapshot._tradeID };
                if ( inoutTransaction.tryPut( TradeStoreLogic::getSessionTable(), sessionKey.view(), TradeSessionRecord{ snapshot, ownerServerID }, expectedVersion ) == false )
                    return false;
                if ( snapshot.isClosed() ) // 닫는 모든 경로가 이 함수를 지나므로 색인 줄을 빠뜨리는 경로가 없다
                {
                    inoutTransaction.put( TradeStoreLogic::getSessionExpiryTable(), ServiceTTLRule::makeTTLIndexKey( snapshot._updated, sessionKey.view() ),
                                          ServiceRecord::kAnyVersion );
                }
                return true;
            }

            /** @brief 닫힌 거래 레코드의 닫은 시각을 읽습니다(보존 쓸기). 열린 거래나 읽지 못하는 레코드는 false 이고 지우지 않습니다. */
            [[nodiscard]] static bool readClosedTimeMs( const ServiceRecord& record, UnixMilliseconds& outTime )
            {
                TradeSnapshot snapshot;
                uint64        ownerServerID = 0;
                if ( decodeSession( record, snapshot, ownerServerID ) == false || snapshot.isClosed() == false )
                    return false;
                outTime = snapshot._updated;
                return true;
            }

            [[nodiscard]] static bool decodeSession( const ServiceRecord& raw, TradeSnapshot& outSnapshot, uint64& outOwnerServerID )
            {
                TradeSessionRecord record;
                if ( TradeStoreLogic::getSessionTable().decode( raw, record ) == false )
                    return false;
                outSnapshot      = std::move( record._snapshot );
                outOwnerServerID = record._ownerServerID;
                return true;
            }

            /** @brief 정산 분개 키를 만듭니다. */
            [[nodiscard]] static bool tryMakeJournalKey( uint64 tradeID, string& outKey )
            {
                return LedgerJournalKey::tryMakeFromToken( "trade", ServiceKeyUtil::makeHex64( tradeID ), outKey );
            }

            static uint64 mixSeed( uint64 value )
            {
                return RandomMix::mix64( value + RandomMix::kGoldenRatio64 );
            }

            static string describeForAudit( const TradeSnapshot& trade )
            {
                string text;
                for ( int32 sideIndex = 0; sideIndex < 2; ++sideIndex )
                {
                    const TradeSide& side = trade._arrSide[sideIndex];
                    text += sideIndex == 0 ? "a=" : ";b=";
                    text += ServiceKeyUtil::makeHex64( side._accountID );
                    for ( const LedgerAssetAmount& leg : side._listLeg )
                    {
                        StringBuilder<>::appendFormatTo( text, ",%#x%#", leg._assetID.getText(), leg._amount );
                    }
                }
                return text;
            }

            static bool isIdleExpired( const TradeSnapshot& trade, const TradeSessionSettings& settings, UnixMilliseconds now )
            {
                if ( trade.isClosed() )
                    return false;
                return now >= settings.computeIdleDeadline( trade );
            }
        };
    } // namespace

    TradeStoreLogic::TradeStoreLogic( IServiceStoreConnection& connection, const ITradePolicy& policy, const ILedgerPolicy& ledgerPolicy, uint64 serverID,
                                      const TradeSessionSettings& settings )
        : _connection{ connection }
        , _policy{ policy, ledgerPolicy }
        , _ledgerPolicy{ ledgerPolicy }
        , _settings{ settings }
        , _serverID{ serverID }
    {
    }

    const ServiceLinkTable& TradeStoreLogic::getActiveTable()
    {
        static const ServiceLinkTable s_table{ "trade_active" };
        return s_table;
    }

    const ServiceIndexTable& TradeStoreLogic::getSessionExpiryTable()
    {
        static const ServiceIndexTable s_table{ "trade_session_expiry" };
        return s_table;
    }

    ServiceTTLRule TradeStoreLogic::makeTTLRule( Duration expireAfter )
    {
        ServiceTTLRule rule;
        rule._table           = getSessionTable();
        rule._ttlIndexTable   = getSessionExpiryTable();
        rule._expireAfter     = expireAfter;
        rule._pfnReadTime     = &TradeStoreLogicInternal::readClosedTimeMs;
        rule._pBackfillSource = ServiceTTLRule::makeRecordBackfillSource<&TradeStoreLogicInternal::readClosedTimeMs>(); // 열린 거래는 닫을 때 줄이 생긴다
        rule._backfillVersion = 0;
        return rule;
    }

    const ServiceIndexTable& TradeStoreLogic::getOwnerTable()
    {
        static const ServiceIndexTable s_table{ "trade_owner" };
        return s_table;
    }

    TradeServiceResult TradeStoreLogic::invite( AccountID fromID, AccountID toID, uint64 seed, UnixMilliseconds now, const IAccountBlockList* pBlockList, TradeSnapshot& outSnapshot )
    {
        using Internal                       = TradeStoreLogicInternal;
        const bool bInvalidTradeParticipants = fromID == kInvalidAccountID || toID == kInvalidAccountID || fromID == toID;
        if ( bInvalidTradeParticipants )
            return TradeServiceResult::fail( OnlineError::kInvalidRequest );
        uint64 candidate = seed;
        return ServiceCommitRunner::run<TradeServiceResult>( _connection, "Trade.Invite", [&]( ServiceCommitAttempt& attempt ) -> optional<TradeServiceResult>
        {
            candidate                  = Internal::mixSeed( candidate );
            const uint64       tradeID = candidate == 0 ? 1 : candidate;
            ServiceTransaction transaction;
            const uint16       allowed = ServiceSanctionStore::validateAllowed( attempt, fromID, ServiceSanctionType::TradeBan, now );
            if ( allowed != OnlineError::kOk )
                return TradeServiceResult::fail( allowed );
            // 상대의 자리는 읽기만 한다. 신청이 상대를 "거래 중" 으로 만들면 신청을 되풀이해 남의 거래를 막을 수 있다 — 자리는 수락이 잡는다
            uint64                   closedTradeID = 0;
            uint64                   fromVersion   = ServiceRecord::kAbsentVersion;
            uint64                   toVersion     = ServiceRecord::kAbsentVersion;
            const TradeServiceResult fromFree      = releaseStaleLink( attempt, fromID, now, TradeResult::AlreadyTrading, closedTradeID, fromVersion, transaction );
            if ( fromFree != TradeResult::Ok )
                return fromFree;
            const TradeServiceResult toFree = releaseStaleLink( attempt, toID, now, TradeResult::PeerBusy, closedTradeID, toVersion, transaction );
            if ( toFree != TradeResult::Ok )
                return toFree;
            // 차단은 친구 신청과 같은 규칙이다. 상대가 나를 막았으면 막음을 드러내지 않고 PeerOffline 으로 답한다(신청 알림이 상대에게 가지 않는다).
            // 막지 않은 사람이 볼 수 있는 답(AlreadyTrading · PeerBusy)을 모두 지난 뒤에 봐야 답으로 막음을 알아내지 못한다.
            if ( pBlockList != nullptr )
            {
                AccountBlockState selfBlock  = AccountBlockState::Unknown;
                AccountBlockState peerBlock  = AccountBlockState::Unknown;
                const bool        bBlockRead = pBlockList->readBlockState( attempt, fromID, toID, selfBlock ) == ServiceStoreResult::Ok &&
                                               pBlockList->readBlockState( attempt, toID, fromID, peerBlock ) == ServiceStoreResult::Ok;
                if ( bBlockRead == false )
                    return TradeServiceResult::fail( OnlineError::kUnavailable );
                if ( selfBlock == AccountBlockState::Blocked )
                    return TradeResult::YouBlocked;
                if ( peerBlock == AccountBlockState::Blocked )
                    return TradeResult::PeerOffline;
            }
            TradeSnapshot trade;
            trade._tradeID               = tradeID;
            trade._created               = now;
            trade._updated               = now;
            trade._state                 = TradeState::Invited;
            trade._arrSide[0]._accountID = fromID;
            trade._arrSide[1]._accountID = toID;
            transaction.put( getActiveTable(), TradeActiveKey{ fromID }.view(), tradeID, fromVersion );
            if ( Internal::stageSession( trade, _serverID, ServiceRecord::kAbsentVersion, transaction ) == false )
                return TradeServiceResult::fail( OnlineError::kInvalidRequest );
            transaction.put( getOwnerTable(), TradeOwnerKey{ _serverID, tradeID }.view(), ServiceRecord::kAbsentVersion );
            ServiceCommitResult      info;
            const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( attempt, transaction, &info );
            if ( committed == ServiceStoreResult::Ok )
            {
                outSnapshot = std::move( trade );
                return TradeResult::Ok;
            }
            if ( committed != ServiceStoreResult::Conflict )
                return TradeServiceResult::fail( OnlineError::kUnavailable );
            return nullopt; // 그사이 다른 서버가 링크를 넣었거나 거래 id 가 겹쳤다. 링크를 넣었으면 다시 읽을 때 바쁨으로 나오고, id 가 겹쳤으면 다음 id 를 쓴다. 어느 쪽이든 다시 시도한다.
        } );
    }

    TradeServiceResult TradeStoreLogic::releaseStaleLink( ServiceCommitAttempt& attempt, AccountID accountID, UnixMilliseconds now, TradeResult busy, uint64& inoutClosedTradeID, uint64& outLinkVersion,
                                                          ServiceTransaction& inoutTransaction )
    {
        uint64                   linkedTradeID = 0;
        const ServiceStoreResult linkRead      = getActiveTable().read( attempt, TradeActiveKey{ accountID }.view(), linkedTradeID, &outLinkVersion );
        if ( linkRead == ServiceStoreResult::NotFound )
            return TradeResult::Ok;
        if ( linkRead != ServiceStoreResult::Ok )
            return TradeServiceResult::fail( OnlineError::kUnavailable );
        // 남은 링크가 있고 그 거래가 닫혔거나 시한이 지났으면 정리하고 이어 간다. 지연 만료이다.
        SessionRead              stale;
        const TradeServiceResult staleRead = readSession( attempt, linkedTradeID, stale );
        const bool               bOrphan   = staleRead.hasError( OnlineError::kNotFound );
        if ( bOrphan )
            return TradeResult::Ok;
        if ( staleRead != TradeResult::Ok )
            return TradeServiceResult::fail( OnlineError::kUnavailable );
        const bool bHandled = stale._snapshot.isClosed() || ( inoutClosedTradeID != 0 && inoutClosedTradeID == linkedTradeID ); // 두 사람의 이전 거래가 같은 것이면 한 번만 닫는다
        if ( bHandled )
            return TradeResult::Ok;
        if ( TradeStoreLogicInternal::isIdleExpired( stale._snapshot, _settings, now ) == false )
            return busy;
        inoutClosedTradeID   = linkedTradeID;
        TradeSnapshot closed = stale._snapshot;
        TradeStateMachine::close( closed, TradeState::Cancelled, TradeCloseReason::Timeout, now );
        if ( TradeStoreLogicInternal::stageSession( closed, stale._ownerServerID, stale._version, inoutTransaction ) == false )
            return TradeServiceResult::fail( OnlineError::kInvalidRequest );
        inoutTransaction.erase( getOwnerTable(), TradeOwnerKey{ stale._ownerServerID, closed._tradeID }.view() );
        return TradeResult::Ok;
    }

    TradeServiceResult TradeStoreLogic::applyCommand( uint64 tradeID, const TradeCommand& command, UnixMilliseconds now, TradeSnapshot& outSnapshot, LedgerTransferResult& outLedger, bool& outbChanged )
    {
        using Internal = TradeStoreLogicInternal;
        outLedger      = LedgerTransferResult{};
        outbChanged    = false;
        return ServiceCommitRunner::run<TradeServiceResult>( _connection, "Trade.Command", [&]( ServiceCommitAttempt& attempt ) -> optional<TradeServiceResult>
        {
            SessionRead              session;
            const TradeServiceResult read = readSession( attempt, tradeID, session );
            if ( read != TradeResult::Ok )
                return read;
            // 당사자가 아니면 스냅숏을 싣지 않는다 — 권한 실패 응답에 남의 거래 내용(물건 · 상대 · 상태)이 나갔다(감사 O-4, Steam 교환 · Nakama 자리).
            if ( session._snapshot.findSideIndex( command._instigatorID ).has_value() == false )
            {
                outSnapshot = TradeSnapshot{};
                return TradeResult::NotParty;
            }
            outSnapshot = session._snapshot;
            if ( session._snapshot.isClosed() )
                return command._type == TradeCommandType::Confirm ? session._snapshot.getConfirmResult() : TradeResult::WrongState; // 재시도이거나 다른 서버가 먼저 처리한 경우이다

            if ( TradeStoreLogicInternal::isIdleExpired( session._snapshot, _settings, now ) )
            {
                optional<TradeServiceResult> serviceResult = closeSession( attempt, session, TradeCloseReason::Timeout, now, outSnapshot );
                if ( serviceResult.has_value() == false || *serviceResult != TradeResult::Ok )
                    return serviceResult;
                outbChanged = true;
                return TradeResult::WrongState;
            }

            // 거래에 들어오거나 정산을 확정하는 명령만 막는다 — 제한이 걸려도 거절 · 취소로 나올 수는 있다
            if ( command._type == TradeCommandType::Accept || command._type == TradeCommandType::Confirm )
            {
                const uint16 allowed = ServiceSanctionStore::validateAllowed( attempt, command._instigatorID, ServiceSanctionType::TradeBan, now );
                if ( allowed != OnlineError::kOk )
                    return TradeServiceResult::fail( allowed );
            }

            TradeSnapshot            next   = session._snapshot;
            const TradeServiceResult result = TradeStateMachine::apply( next, command, _policy, now );
            if ( result != TradeResult::Ok )
                return result;
            if ( command._type == TradeCommandType::SetOffer || command._type == TradeCommandType::Lock )
            {
                // 위에서 당사자를 확인했다 — 그래도 클라이언트 명령 경로라 멈추지 않고 거절한다.
                const optional<int32> sideIndex = next.findSideIndex( command._instigatorID );
                if ( sideIndex.has_value() == false )
                    return TradeResult::NotParty;
                TradeSide&               side    = next._arrSide[*sideIndex];
                const TradeServiceResult checked = command._type == TradeCommandType::SetOffer ? fillOfferedItems( attempt, side ) : evaluateFunds( attempt, side );
                if ( checked != TradeResult::Ok )
                    return checked;
            }

            ServiceTransaction transaction;
            StagedSettlement   settlement{ LedgerTransferRequest{ _ledgerPolicy } };
            if ( command._type == TradeCommandType::Accept )
            {
                // 받은 쪽의 자리는 여기서 잡는다. 여러 사람에게서 신청을 받아도 수락한 하나만 열린다
                uint64                   closedTradeID = 0;
                uint64                   linkVersion   = ServiceRecord::kAbsentVersion;
                const TradeServiceResult linkFree      = releaseStaleLink( attempt, command._instigatorID, now, TradeResult::AlreadyTrading, closedTradeID, linkVersion, transaction );
                if ( linkFree != TradeResult::Ok )
                    return linkFree;
                transaction.put( getActiveTable(), TradeActiveKey{ command._instigatorID }.view(), tradeID, linkVersion );
            }
            if ( next._state == TradeState::Open && next.isBothConfirmed() )
            {
                const TradeServiceResult settled = stageSettlement( attempt, tradeID, command, now, next, transaction, settlement, outLedger );
                if ( settled != TradeResult::Ok )
                    return settled;
            }

            if ( next.isClosed() )
            {
                if ( stageClosedTrade( session, next, tradeID, now, transaction ) == false )
                    return TradeServiceResult::fail( OnlineError::kInvalidRequest );
            }
            else if ( Internal::stageSession( next, session._ownerServerID, session._version, transaction ) == false )
            {
                return TradeServiceResult::fail( OnlineError::kInvalidRequest );
            }

            const ServiceStoreResult committed = attempt.commit( transaction );
            if ( committed == ServiceStoreResult::Ok )
            {
                outSnapshot = next;
                outbChanged = true;
                return next._state == TradeState::Failed ? next.getConfirmResult() : TradeResult::Ok;
            }
            if ( committed == ServiceStoreResult::Conflict || committed == ServiceStoreResult::Unavailable )
            {
                // 다른 서버나 앞선 시도가 같은 분개로 이미 정산했는지 원장이 가려 준다. 응답이 유실된 경우도 포함한다. 분개가 있으면 다음 반복의 읽기가 Settled 이다.
                if ( settlement._bStaged && LedgerStore::resolveConflict( _connection, settlement._request, outLedger ) == LedgerResult::Ok )
                {
                    outbChanged = true; // 답만 잃은 이 호출의 정산일 수 있다 — 아무도 알리지 않는 것보다 두 번 알리는 편이 낫다
                    return nullopt;
                }
                if ( committed == ServiceStoreResult::Unavailable )
                    return TradeServiceResult::fail( OnlineError::kUnavailable );
                return nullopt; // 상대가 그사이 바꿨으므로 다시 읽고 다시 시도한다
            }
            return TradeServiceResult::fail( OnlineError::kInvalidRequest );
        } );
    }

    TradeServiceResult TradeStoreLogic::closeIfIdle( uint64 tradeID, UnixMilliseconds now, TradeSnapshot& outSnapshot )
    {
        return ServiceCommitRunner::run<TradeServiceResult>( _connection, "Trade.CloseIfIdle", [&]( ServiceCommitAttempt& attempt ) -> optional<TradeServiceResult>
        {
            SessionRead              session;
            const TradeServiceResult read = readSession( attempt, tradeID, session );
            if ( read != TradeResult::Ok )
                return read;
            outSnapshot = session._snapshot;
            if ( TradeStoreLogicInternal::isIdleExpired( session._snapshot, _settings, now ) == false )
                return TradeResult::WrongState;
            return closeSession( attempt, session, TradeCloseReason::Timeout, now, outSnapshot );
        } );
    }

    TradeServiceResult TradeStoreLogic::closeForAccount( AccountID accountID, TradeCloseReason reason, UnixMilliseconds now, TradeSnapshot& outSnapshot )
    {
        return ServiceCommitRunner::run<TradeServiceResult>( _connection, "Trade.CloseForAccount", [&]( ServiceCommitAttempt& attempt ) -> optional<TradeServiceResult>
        {
            uint64                   linkedTradeID = 0;
            const ServiceStoreResult linkRead      = getActiveTable().read( attempt, TradeActiveKey{ accountID }.view(), linkedTradeID );
            if ( linkRead == ServiceStoreResult::NotFound )
                return TradeServiceResult::fail( OnlineError::kNotFound );
            if ( linkRead != ServiceStoreResult::Ok )
                return TradeServiceResult::fail( OnlineError::kUnavailable );
            SessionRead              session;
            const TradeServiceResult read = readSession( attempt, linkedTradeID, session );
            if ( read != TradeResult::Ok )
                return read;
            outSnapshot = session._snapshot;
            if ( session._snapshot.isClosed() )
                return TradeResult::WrongState;
            return closeSession( attempt, session, reason, now, outSnapshot );
        } );
    }

    TradeServiceResult TradeStoreLogic::recoverOwned( UnixMilliseconds now, vector<TradeSnapshot>& outListClosed )
    {
        using Internal = TradeStoreLogicInternal;
        // 이 서버가 연 거래를 끝까지 닫는다 — 한 쪽만 닫으면 뒤의 거래는 주인 서버가 없는 채 열려 남는다(기동 때 한 번만 돈다)
        TradeServiceResult       recovered = TradeResult::Ok;
        const ServiceStoreResult listed    = ServiceRecordReader::visitAll( _connection, getOwnerTable(), TradeOwnerKey::makePrefix( _serverID ), Internal::kRecoverPageSize,
                                                                            [&]( const ServiceRecord& owned )
        {
            recovered = recoverOne( owned, now, outListClosed );
            return recovered == TradeResult::Ok;
        } );
        if ( recovered != TradeResult::Ok )
            return recovered;
        return listed == ServiceStoreResult::Ok ? TradeServiceResult{ TradeResult::Ok } : TradeServiceResult::fail( OnlineError::kUnavailable );
    }

    TradeServiceResult TradeStoreLogic::recoverOne( const ServiceRecord& owned, UnixMilliseconds now, vector<TradeSnapshot>& outListClosed )
    {
        uint64 ownerServerID = 0;
        uint64 tradeID       = 0;
        if ( TradeOwnerKey::tryParse( owned._key, ownerServerID, tradeID ) == false )
            return TradeResult::Ok;
        return ServiceCommitRunner::run<TradeServiceResult>( _connection, "Trade.Recover", [&]( ServiceCommitAttempt& attempt ) -> optional<TradeServiceResult>
        {
            SessionRead              session;
            const TradeServiceResult read    = readSession( attempt, tradeID, session );
            const bool               bClosed = read == TradeResult::Ok && session._snapshot.isClosed();
            if ( read.hasError( OnlineError::kNotFound ) || bClosed )
            {
                ServiceTransaction transaction;
                transaction.erase( getOwnerTable(), owned._key );
                return attempt.commitAnswer( transaction, TradeServiceResult{ TradeResult::Ok } );
            }
            if ( read != TradeResult::Ok )
                return read;
            TradeSnapshot                      closed;
            const optional<TradeServiceResult> serviceResult = closeSession( attempt, session, TradeCloseReason::ServerRestart, now, closed );
            if ( serviceResult.has_value() && *serviceResult == TradeResult::Ok )
                outListClosed.push_back( std::move( closed ) );
            return serviceResult;
        } );
    }

    TradeServiceResult TradeStoreLogic::readSession( IServiceStoreConnection& connection, uint64 tradeID, SessionRead& outSession )
    {
        ServiceRecord            raw;
        const ServiceStoreResult read = connection.readRecord( getSessionTable(), TradeSessionKey{ tradeID }.view(), raw );
        if ( read == ServiceStoreResult::NotFound )
            return TradeServiceResult::fail( OnlineError::kNotFound );
        if ( read != ServiceStoreResult::Ok )
            return TradeServiceResult::fail( OnlineError::kUnavailable );
        if ( TradeStoreLogicInternal::decodeSession( raw, outSession._snapshot, outSession._ownerServerID ) == false )
            return TradeServiceResult::fail( OnlineError::kUnavailable ); // 손상은 읽기가 오류 로그로 남겼다
        outSession._version = raw._version;
        return TradeResult::Ok;
    }

    optional<TradeServiceResult> TradeStoreLogic::closeSession( ServiceCommitAttempt& attempt, const SessionRead& session, TradeCloseReason reason, UnixMilliseconds now, TradeSnapshot& outClosed )
    {
        TradeSnapshot closed = session._snapshot;
        TradeStateMachine::close( closed, TradeState::Cancelled, reason, now );
        ServiceTransaction transaction;
        if ( stageClose( session, closed, transaction ) == false )
            return TradeServiceResult::fail( OnlineError::kInvalidRequest );
        const optional<TradeServiceResult> answer = attempt.commitAnswer( transaction, TradeServiceResult{ TradeResult::Ok } );
        if ( answer.has_value() && *answer == TradeResult::Ok )
            outClosed = std::move( closed );
        return answer;
    }

    TradeServiceResult TradeStoreLogic::stageSettlement( ServiceCommitAttempt& attempt, uint64 tradeID, const TradeCommand& command, UnixMilliseconds now, TradeSnapshot& inoutNext, ServiceTransaction& inoutTransaction,
                                                         StagedSettlement& outStage, LedgerTransferResult& outLedger )
    {
        // 제시 때 본 규칙을 정산 직전에 다시 본다. 레코드는 앞 실행(카탈로그가 바뀌기 전)이 썼을 수 있고, 이전 불가 자산이 하나라도 있으면 아무것도 옮기지 않는다
        for ( const TradeSide& side : inoutNext._arrSide )
        {
            const TradeServiceResult validated = TradeStateMachine::validateOffer( side._listLeg, _policy );
            if ( validated != TradeResult::Ok )
                return validated;
        }
        LedgerTransferRequest& request = outStage._request;
        if ( TradeStoreLogicInternal::tryMakeJournalKey( tradeID, request._journalKey ) == false )
            return TradeServiceResult::fail( OnlineError::kInvalidRequest );
        request._reason         = "trade.settle";
        request._time           = now;
        request._instigatorType = LedgerInstigatorType::Player;
        request._instigatorID   = command._instigatorID; // 마지막 확정이다. 분개는 두 계정 모두의 내역에 들어간다
        for ( int32 sideIndex = 0; sideIndex < 2; ++sideIndex )
        {
            const TradeSide& giver    = inoutNext._arrSide[sideIndex];
            const TradeSide& receiver = inoutNext._arrSide[1 - sideIndex];
            for ( const LedgerAssetAmount& leg : giver._listLeg )
            {
                request._listPosting.push_back(
                    LedgerPosting{ LedgerHolder::makeAccount( giver._accountID ), LedgerHolder::makeAccount( receiver._accountID ), leg._assetID, leg._amount } );
            }
        }
        if ( request._listPosting.empty() )
        {
            TradeStateMachine::close( inoutNext, TradeState::Settled, TradeCloseReason::None, now ); // 빈 거래도 닫는다. 원장은 건드리지 않는다
            return TradeResult::Ok;
        }
        const LedgerResult staged = LedgerStore::stageTransfer( attempt, request, inoutTransaction, outLedger );
        if ( staged == LedgerResult::InsufficientFunds || staged == LedgerResult::CapExceeded )
        {
            inoutTransaction.clear(); // 원장 부분은 붙지 않았으므로 거래만 실패로 닫는다
            TradeStateMachine::close( inoutNext, TradeState::Failed, staged == LedgerResult::InsufficientFunds ? TradeCloseReason::InsufficientFunds : TradeCloseReason::CapExceeded,
                                      now );
            return TradeResult::Ok;
        }
        if ( staged == LedgerResult::AccountDeleted )
        {
            inoutTransaction.clear(); // 상대가 탈퇴로 지워졌다 — 원장 부분은 붙지 않았으므로 거래만 실패로 닫는다(다시 해도 갈 곳이 없다)
            TradeStateMachine::close( inoutNext, TradeState::Failed, TradeCloseReason::PartyLeft, now );
            return TradeResult::Ok;
        }
        if ( staged == LedgerResult::Invalid )
        {
            inoutTransaction.clear(); // 올린 뒤 다른 길로 넘긴 장비의 이전 횟수가 바닥났다 — 다시 확정해도 같은 답이라 열어 두지 않고 실패로 닫는다
            TradeStateMachine::close( inoutNext, TradeState::Failed, TradeCloseReason::NotTradable, now );
            return TradeResult::Ok;
        }
        if ( staged != LedgerResult::Ok )
            return LedgerStore::toRequestResult<TradeResult>( staged );
        if ( outLedger._bReplayed == SW_FALSE )
        {
            bool bSame = false;
            if ( hasSameOfferedItems( attempt, inoutNext, bSame ) == false )
                return TradeServiceResult::fail( OnlineError::kUnavailable );
            if ( bSame == false )
            {
                inoutTransaction.clear(); // 올린 뒤 작업장에서 닳거나 바뀐 장비다 — 상대가 보고 확정한 것이 아니므로 옮기지 않는다
                outLedger = LedgerTransferResult{};
                TradeStateMachine::close( inoutNext, TradeState::Failed, TradeCloseReason::NotTradable, now );
                return TradeResult::Ok;
            }
        }
        outStage._bStaged = outLedger._bReplayed == SW_FALSE;
        TradeStateMachine::close( inoutNext, TradeState::Settled, TradeCloseReason::None, now ); // 분개가 이미 있으면 정산은 끝난 것이다
        return TradeResult::Ok;
    }

    bool TradeStoreLogic::stageClosedTrade( const SessionRead& session, const TradeSnapshot& closed, uint64 tradeID, UnixMilliseconds now, ServiceTransaction& inoutTransaction )
    {
        if ( stageClose( session, closed, inoutTransaction ) == false )
            return false;
        if ( closed._state == TradeState::Cancelled )
            return true;
        ServiceAuditEntry audit;
        audit._instigator = ServiceAuditLog::kSystemInstigator;
        audit._action     = closed._state == TradeState::Settled ? "trade.settle" : "trade.fail";
        StringBuilder<constant::buffer::kMax64> subject;
        subject.appendFormat( "trade.%#", ServiceKeyUtil::makeHex64( tradeID ) );
        audit._subject = subject.toString();
        audit._after   = TradeStoreLogicInternal::describeForAudit( closed );
        audit._time    = now < UnixMilliseconds{} ? UnixMilliseconds{} : now;
        ServiceAuditLog::stageEntry( inoutTransaction, audit, tradeID, TradeStoreLogicInternal::kSettleAuditUnique );
        return true;
    }

    bool TradeStoreLogic::stageClose( const SessionRead& session, const TradeSnapshot& closed, ServiceTransaction& inoutTransaction )
    {
        if ( TradeStoreLogicInternal::stageSession( closed, session._ownerServerID, session._version, inoutTransaction ) == false )
            return false;
        inoutTransaction.erase( getActiveTable(), TradeActiveKey{ closed._arrSide[0]._accountID }.view() );
        if ( session._snapshot._state != TradeState::Invited ) // 답하지 않은 신청은 받은 쪽의 자리를 잡지 않았다. 그 자리는 다른 거래의 것일 수 있다
            inoutTransaction.erase( getActiveTable(), TradeActiveKey{ closed._arrSide[1]._accountID }.view() );
        inoutTransaction.erase( getOwnerTable(), TradeOwnerKey{ session._ownerServerID, closed._tradeID }.view() );
        return true;
    }

    TradeServiceResult TradeStoreLogic::evaluateFunds( ServiceCommitAttempt& attempt, const TradeSide& side )
    {
        for ( const LedgerAssetAmount& leg : side._listLeg )
        {
            LedgerBalance balance;
            if ( LedgerStore::readBalance( attempt, LedgerHolder::makeAccount( side._accountID ), leg._assetID, balance ) != ServiceStoreResult::Ok )
                return TradeServiceResult::fail( OnlineError::kUnavailable );
            if ( balance._amount < leg._amount )
                return TradeServiceResult::fail( OnlineError::kInsufficientFunds );
        }
        return TradeResult::Ok;
    }

    bool TradeStoreLogic::hasSameOfferedItems( ServiceCommitAttempt& attempt, const TradeSnapshot& snapshot, bool& outbSame )
    {
        outbSame = true;
        for ( const TradeSide& side : snapshot._arrSide )
        {
            for ( const LedgerItem& offered : side._listItem )
            {
                LedgerItemState current;
                if ( LedgerStore::readItem( attempt, offered._assetID, current ) != ServiceStoreResult::Ok )
                    return false;
                outbSame = outbSame && LedgerItemState::isSame( offered._state, current );
            }
        }
        return true;
    }

    TradeServiceResult TradeStoreLogic::fillOfferedItems( ServiceCommitAttempt& attempt, TradeSide& inoutSide )
    {
        inoutSide._listItem.clear();
        for ( const LedgerAssetAmount& leg : inoutSide._listLeg )
        {
            if ( leg._assetID.getType() != LedgerAssetType::ItemInstance )
                continue;
            // 남의 장비를 올려 상대에게 보이지 못하게, 개체는 잠금을 기다리지 않고 올릴 때 소유를 본다
            LedgerBalance balance;
            if ( LedgerStore::readBalance( attempt, LedgerHolder::makeAccount( inoutSide._accountID ), leg._assetID, balance ) != ServiceStoreResult::Ok )
                return TradeServiceResult::fail( OnlineError::kUnavailable );
            if ( balance._amount < leg._amount )
                return TradeServiceResult::fail( OnlineError::kInsufficientFunds );
            LedgerItem               item{ leg._assetID, {} };
            const ServiceStoreResult read = LedgerStore::readItem( attempt, leg._assetID, item._state );
            if ( read != ServiceStoreResult::Ok && read != ServiceStoreResult::NotFound )
                return TradeServiceResult::fail( OnlineError::kUnavailable );
            if ( read == ServiceStoreResult::NotFound || item._state.isTransferable() == false )
                return TradeResult::NotTradable;
            inoutSide._listItem.push_back( std::move( item ) );
        }
        return TradeResult::Ok;
    }
} // namespace sw

#include "TradeStoreLogic.cpp.gen.inl"

namespace sw
{
    const ServiceRecordTable<TradeSessionRecord>& TradeStoreLogic::getSessionTable()
    {
        static const ServiceRecordTable<TradeSessionRecord> s_table{ "trade_session" };
        return s_table;
    }
} // namespace sw
