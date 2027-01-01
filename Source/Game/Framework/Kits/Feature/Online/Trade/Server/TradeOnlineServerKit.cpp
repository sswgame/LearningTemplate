#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Time/Duration.h"

#include "Engine/Network/Server/IServerService.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/AccountPresence.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IBalanceChangedListener.h"
#include "Game/Framework/Kits/Feature/Online/Trade/Server/TradeLogic.h"
#include "Game/Framework/Kits/Feature/Online/Trade/Server/TradeService.h"
#include "Game/Framework/Kits/Feature/Online/Trade/Server/TradeSessionSettings.h"
#include "Game/Framework/Kits/Feature/Online/Trade/Server/TradeStateMachine.h"
#include "Game/Framework/Kits/Feature/Online/Trade/Server/TradeStoreLogic.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountBlockList.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDeletionListener.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDirectory.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"

// 거래 키트의 서버 조립 — 거래 서비스(양쪽 확정 → 원장 분개 하나로 정산)와 바인딩을 만든다. 상대 찾기는 계정 키트(필수), 다른 서버의 상대는 접속 상태,
// 계정 잔액 상한과 이전 가능 여부는 경제 키트의 원장 정책을 받는다(필수 의존). 신청의 차단 확인은 친구 키트의 차단 목록을 받는다(없으면 차단이 없다).
// 설정은 `TradeKitConfig` 이다.

namespace sw
{
    /** @brief 거래 키트의 서버 설정입니다. */
    REFLECT()
    struct TradeKitConfig
    {
        REFLECT_BODY();
        /** @brief 종류 전체를 거래할 수 있는 자산 종류입니다(예: `Item`). 이 목록과 `_listTradableDefinitionID` 가운데 하나는 비어 있지 않아야 합니다. */
        PROPERTY()
        vector<LedgerAssetType> _listTradableType{};
        /** @brief 거래할 수 있는 정의 id 입니다(예: `cur.gold`). 인스턴스 아이템은 정의 id `item.<정의>` 로 맞춘다(`LedgerAssetID::getDefinitionID`). */
        PROPERTY()
        vector<string> _listTradableDefinitionID{};
        /** @brief 한쪽이 내놓을 수 있는 자산 줄 수입니다. */
        PROPERTY( Required, Min = 1 )
        int32 _maxLegsPerSide{ 0 };
        /** @brief 닫힌 거래 레코드의 TTL 입니다. TTL 쓸기가 닫은 뒤 이 기간이 지난 거래를 지웁니다(분쟁 조회 기간). */
        PROPERTY( Required )
        ServiceTTLConfig _closedSessionTTL{};
        /** @brief 거래 한 건의 시한입니다. */
        PROPERTY( Required )
        TradeSessionSettings _session{};
        /** @brief 거래 신청의 계정별 속도 제한입니다. */
        PROPERTY( Required )
        TradeInviteSettings _invite{};
    };

    namespace
    {
        /** @brief 설정의 자산 종류와 정의 id 로 거래 가능 여부를 답하는 거래 정책입니다. 게임이 더 세밀한 규칙을 원하면 자기 정책으로 조립합니다. */
        class ConfigTradePolicy final : public ITradePolicy
        {
        public:
            vector<LedgerAssetID> _listTradableDefinitionID; ///< 설정의 `_listTradableDefinitionID` 글을 읽은 값(키트 조립의 `initialize` 가 채운다)

            explicit ConfigTradePolicy( const TradeKitConfig& config )
                : _listTradableDefinitionID{}
                , _config{ config }
            {
            }

            bool isTradable( const LedgerAssetID& assetID ) const override
            {
                return VectorUtil::contains( _config._listTradableType, assetID.getType() ) || VectorUtil::contains( _listTradableDefinitionID, assetID.getDefinitionID() );
            }
            int32 getMaxLegsPerSide() const override { return _config._maxLegsPerSide; }

        private:
            const TradeKitConfig& _config; ///< 키트 조립이 든 설정을 빌려 읽는다(조립보다 오래 살지 않는다)
        };

        /**
         * @class TradeOnlineServerKit
         * @brief 거래 키트의 서버 조립입니다.
         */
        // 원장 정책은 필수다. 정산이 계정 상한과 이전 불가 자산을 가르는 기준이라 경제 키트 없이 서면 유료 재화가 상대 계정으로 간다.
        class TradeOnlineServerKit final : public OnlineServerKit<OnlineKitRequired<const ILedgerPolicy, IAccountDirectory>, OnlineKitOptional<AccountPresence, IBalanceChangedListener, const IAccountBlockList>>
        {
        public:
            TradeOnlineServerKit()
                : _config{}
                , _policy{ _config }
                , _logic{}
                , _service{}
            {
            }

            [[nodiscard]] expected<void> initialize( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, const Dependencies& ) override
            {
                expected<void> result = entry.readSettings( _config );
                if ( result.has_value() == false )
                    return result;
                if ( _config._listTradableType.empty() && _config._listTradableDefinitionID.empty() )
                    return unexpected( Error{ Error::Type::InvalidArgument, "the trade kit needs at least one _listTradableType or _listTradableDefinitionID entry" } );
                for ( const string& text : _config._listTradableDefinitionID )
                {
                    const optional<LedgerAssetID> definitionID = LedgerAssetID::tryParse( text );
                    if ( definitionID.has_value() == false || definitionID->getDefinitionID() != *definitionID )
                        return unexpected( Error{ Error::Type::InvalidArgument, "a _listTradableDefinitionID entry is not a ledger definition id (cur.<name>, item.<name> or a custom id)" } );
                    _policy._listTradableDefinitionID.push_back( *definitionID );
                }
                expected<void> registerServerServiceResult = registerServerService( context, entry, &_service );
                if ( registerServerServiceResult.has_value() == false )
                    return registerServerServiceResult;
                return addTTLRule( context, entry, TradeStoreLogic::makeTTLRule( _config._closedSessionTTL.getExpireAfter() ), _config._closedSessionTTL );
            }

            expected<void> start( OnlineServerKitContext& context, const Dependencies& interfaces, const UnorderedDependencies& ) override
            {
                if ( context._pRouter == nullptr )
                    return unexpected( Error{ Error::Type::InvalidArgument, "the trade kit needs a cache (per-account invite windows across servers)" } );
                _logic.initialize( *context._pStore, _policy, interfaces.get<const ILedgerPolicy>(), context._serverID, _config._session );
                _logic.setBlockList( interfaces.find<const IAccountBlockList>() ); // 친구 키트(신청의 차단 확인)
                // 상대 찾기와 원장 정책은 필수 키트라 정렬이 없으면 기동 오류로 막았다.
                _service.initialize( &_logic, &interfaces.get<IAccountDirectory>(), interfaces.find<AccountPresence>(), _config._invite, context._metricRegistry );
                _service.attachCache( *context._pRouter );                                     // 호스트가 선 뒤에야 라우터가 있다
                _service.setBalanceNotification( interfaces.find<IBalanceChangedListener>() ); // 경제 키트(정산 잔액 변경 알림)
                _logic.recoverOwnedTrades( context._now );                                     // 앞 실행이 연 채 멈춘 거래를 닫는다 — 부르는 곳이 없어 당사자가 시한까지 묶여 있었다. 다른 키트와 같은 서버 시각이다
                return {};
            }

            /**
             * @brief 거래 레코드는 정산 분쟁의 근거라 닫힌 뒤 TTL(`_closedSessionTTL`)까지 남기고 보존 규칙이 지운다 — 원장 분개와 같은 보존 예외(GDPR 17 조 3 항 (b) · (e)).
             *        열린 거래는 만료가 닫고, 지운 계정이 낀 정산은 원장의 AccountDeleted 로 PartyLeft 실패가 된다. 따로 지울 표가 없다.
             */
            const IAccountDeletionListener* getAccountDeletionListener() const override { return nullptr; }

            /** @brief 종료 드레인이 기다릴 진행 중인 일 — 정산을 맡긴 요청과 열려 있는 거래(재시작 복구가 마무리하지만 서버가 비는 동안 끝나는 편이 낫다). */
            int32 getOpenJobCount() const override { return _logic.getPendingCount() + _logic.getOpenTradeCount(); }

            void beginShutdown( const ServerShutdownNotification& notification ) override
            {
                // 새 일을 막는 길은 없고(클라이언트는 `NetSessionShutdownNotificationMessage` 로 먼저 사유를 받는다) 드레인이 끝나기를 기다리는 일의 수만 남긴다 — 운영자가 왜 오래 걸리는지 로그로 본다.
                SW_LOG_INFO_ID( "TradeOnlineServerKit.TradeKitShutdownDrain", "Trade kit: shutdown drain starts with %# open job(s), grace %# s", getOpenJobCount(), notification._graceSeconds );
            }

            void stop() override
            {
                if ( isStarted() )
                    _service.shutdown();
            }

            void shutdown() override
            {
                // 거래 로직은 맡긴 정산 일을 회수한 뒤(저장소를 종료한 뒤) 종료한다 — 정산 중 거래는 재시작 복구가 마무리한다.
                if ( isStarted() )
                    _logic.shutdown();
            }

        private:
            TradeKitConfig    _config; ///< 키트 설정 그대로. 정책과 거래 로직이 빌려 읽는다
            ConfigTradePolicy _policy;
            TradeLogic        _logic;
            TradeService      _service;
        };
    } // namespace

    const OnlineServerKitAutoRegister<TradeOnlineServerKit> s_tradeOnlineServerKitAutoRegister{ OnlineServerKitName::kTrade };
} // namespace sw

#include "TradeOnlineServerKit.cpp.gen.inl"
