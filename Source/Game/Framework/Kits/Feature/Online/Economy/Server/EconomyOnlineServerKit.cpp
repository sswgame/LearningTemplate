#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/CurrencyCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/OfferCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyService.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyStoreLogic.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/IReceiptValidator.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/ReceiptProviderConfig.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/AccountPresence.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderGroup.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ServiceIdempotency.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountBlockList.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDeletionListener.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountExternalLinks.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountNameIndex.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"

// 경제 키트의 서버 조립 — 화폐 · 상품 · 아이템 카탈로그를 읽어 경제 서비스를 만들고, 화폐 카탈로그를 원장 정책(계정 잔액 상한)으로 문맥에 내놓는다(우편함 · GM · 거래가 쓴다).
// 설정은 `EconomyKitConfig` 이다.

namespace sw
{
    namespace
    {
        /**
         * @class EconomyOnlineServerKit
         * @brief 경제 키트의 서버 조립입니다. 카탈로그는 저장소 스레드가 읽으므로 서비스보다 오래 살고 읽은 뒤 바꾸지 않습니다.
         */
        class EconomyOnlineServerKit final
            : public OnlineServerKit<OnlineKitRequired<>, OnlineKitOptional<AccountPresence, const IAccountExternalLinks, const IAccountNameIndex>, OnlineKitUnordered<const IAccountBlockList>>
        {
        public:
            EconomyOnlineServerKit()
                : _pCurrencyCatalog{}
                , _pOfferCatalog{}
                , _pItemCatalog{}
                , _ledgerPolicy{}
                , _receiptProviders{}
                , _receiptRegistry{}
                , _service{}
            {
            }

            [[nodiscard]] expected<void> initialize( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, const Dependencies& interfaces ) override
            {
                EconomyKitConfig kitConfig;
                expected<void>   readSettingsResult = entry.readSettings( kitConfig );
                if ( readSettingsResult.has_value() == false )
                    return readSettingsResult;
                _pCurrencyCatalog = kitConfig._currencyCatalog.load().snapshot();
                if ( _pCurrencyCatalog == nullptr )
                    return unexpected( Error{ Error::Type::NotFound, "the currency catalog could not be read", kitConfig._currencyCatalog.path() } );
                _pOfferCatalog = kitConfig._offerCatalog.load();
                if ( _pOfferCatalog == nullptr )
                    return unexpected( Error{ Error::Type::NotFound, "the offer catalog could not be read", kitConfig._offerCatalog.path() } );
                _pItemCatalog = kitConfig._itemCatalog.load().snapshot();
                if ( kitConfig._itemCatalog.empty() == false && _pItemCatalog == nullptr )
                    return unexpected( Error{ Error::Type::NotFound, "the item catalog could not be read", kitConfig._itemCatalog.path() } );
                const optional<string> undefinedAsset = _pOfferCatalog.snapshot()->findUndefinedAsset( *_pCurrencyCatalog, _pItemCatalog.get() );
                if ( undefinedAsset.has_value() )
                    return unexpected( Error{ Error::Type::InvalidArgument, "an offer uses an asset the currency or item catalog does not define (item grants need _itemCatalog)", *undefinedAsset } );
                const bool bStashPriceDefined = _pCurrencyCatalog->findCurrency( kitConfig._stash._expansionCurrency ) != nullptr;
                if ( bStashPriceDefined == false || kitConfig._stash.isValidTotalSlotCount() == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "_stash needs an _expansionCurrency of the currency catalog and a total slot count within the reply list limit", kitConfig._stash._expansionCurrency } );
                const EconomyMarketSettings& market = kitConfig._market;
                if ( market.isEnabled() )
                {
                    const CurrencyDef* pPrice = _pCurrencyCatalog->findCurrency( market._priceCurrency );
                    const bool         bPrice = pPrice != nullptr && pPrice->_bPaid == false; // 유료 재화는 계정 사이로 옮길 수 없다
                    if ( bPrice == false || market.makeScopeKey().has_value() == false )
                        return unexpected( Error{ Error::Type::InvalidArgument, "_market needs an unpaid _priceCurrency of the currency catalog, 1 <= _minPrice <= _maxPrice, a listing count and duration, an expiry sweep interval and count, a request span and limit, and the names its _scope uses", market._priceCurrency } );
                }
                const EconomyWorkshopSettings& workshop = kitConfig._workshop;
                if ( workshop.isEnabled() )
                {
                    const CurrencyDef* pPrice = _pCurrencyCatalog->findCurrency( workshop._currency );
                    const bool         bPrice = pPrice != nullptr && pPrice->_bPaid == false && pPrice->isVirtual() == false;
                    const bool         bRule  = _pItemCatalog != nullptr && workshop._maxWearPerReport > 0.0f;
                    if ( bPrice == false || bRule == false )
                        return unexpected( Error{ Error::Type::InvalidArgument, "_workshop needs an unpaid, non-virtual _currency of the currency catalog, a positive _maxWearPerReport and the _itemCatalog", workshop._currency } );
                }
                // 여기부터 실패하면 세운 것을 스스로 내린다 — 초기화에 실패한 키트는 stop · shutdown 을 받지 않는다.
                expected<void> providers = createReceiptProviders( entry, context, kitConfig ).and_then( [&]
                { return validateRefundRetention( *context._pConfig, _receiptProviders.getProviderCount() > 0 ); } );
                if ( providers.has_value() == false )
                {
                    _receiptRegistry.shutdown();
                    shutdown();
                    return providers;
                }
                EconomyService::Desc settings;
                settings._pCurrencyCatalog                 = _pCurrencyCatalog.get();
                settings._pOfferCatalog                    = _pOfferCatalog;
                settings._pItemCatalog                     = _pItemCatalog.get();
                settings._pReceiptRegistry                 = &_receiptRegistry;
                settings._pScheduler                       = context._pScheduler;                                          // 원장 보존 검사를 매일 서버 하나가 돌린다
                settings._pRandomSource                    = &GameInstanceSubsystem::getSubsystem<INetSecurityProvider>(); // 확률 상품 추첨
                settings._pPresence                        = interfaces.find<AccountPresence>();                           // 계정 키트(다른 서버에 붙은 계정에 잔액 변경 알림을 중계). 선택 의존이라 먼저 섰다
                settings._pExternalLinks                   = interfaces.find<const IAccountExternalLinks>();               // 계정 키트(영수증 구매자를 외부 로그인으로 묶는 제공자가 쓴다 — 그런 제공자가 있는데 없으면 서비스가 거절한다)
                static_cast<EconomyKitConfig&>( settings ) = std::move( kitConfig );
                settings._pNameIndex                       = interfaces.find<const IAccountNameIndex>(); // 계정 키트(선물 받는 사람을 이름으로 찾는다)
                EconomyService& service                    = _service.emplace( context._metricRegistry );
                if ( service.initialize( *context._pStore, settings ) == false )
                {
                    _receiptRegistry.shutdown();
                    shutdown();
                    return unexpected( Error{ Error::Type::InvalidArgument, "the economy service refused its settings (see the error above)" } );
                }
                // 원장 정책은 우편함 · GM · 거래가, 잔액 변경 알림은 GM 키트가 지급 · 회수 뒤에 쓴다.
                EconomyLedgerPolicy& ledgerPolicy = _ledgerPolicy.emplace( _pCurrencyCatalog->getLedgerPolicy(), _pItemCatalog.get() );
                expected<void>       exposed      = registerServerService( context, entry, &service )
                                                        .and_then( [&]
                { return exposeInterface<const ILedgerPolicy>( context, entry, ledgerPolicy ); } )
                                                        .and_then( [&]
                { return exposeInterface<IBalanceChangedListener>( context, entry, service.getBalanceListener() ); } )
                                                        .and_then( [&]
                { return ServiceIdempotency::addTTLRule( context, entry ); } ); // 작업장 응답의 멱등 기록
                if ( exposed.has_value() == false )
                {
                    stop();
                    shutdown();
                }
                return exposed;
            }

            expected<void> start( OnlineServerKitContext& context, const Dependencies&, const UnorderedDependencies& unordered ) override
            {
                if ( context._pRouter == nullptr )
                    return unexpected( Error{ Error::Type::InvalidArgument, "the economy kit needs a cache (per-account receipt redeem window across servers)" } );
                _service->attachCache( *context._pRouter ); // 호스트가 선 뒤에야 라우터가 있다. 서비스는 `initialize` 에서 섰다
                // 친구 키트는 순서 없는 목록에 적는다 — 친구 키트가 이 키트의 원장 정책에 의존해 순환이 된다.
                _service->setBlockList( unordered.find<const IAccountBlockList>() );
                return {};
            }

            /** @brief 탈퇴한 계정의 구매 수 · 창고 · 멱등 기록을 지운다(`EconomyStoreLogic::deleteAccount`) — 계정 잔액은 탈퇴 정리가 원장에서 소각한다. */
            const IAccountDeletionListener* getAccountDeletionListener() const override { return &_accountDeletionListener; }

            /** @brief 종료 드레인이 기다릴 진행 중인 일 — 끝나지 않은 지급 · 구매 · 환불 호출(돈이 오가는 일이라 끊지 않고 마무리한다). */
            int32 getOpenJobCount() const override { return _service.has_value() ? _service->getOpenJobCount() : 0; }

            void stop() override
            {
                // 맡긴 저장 일과 영수증 검증을 회수한다(저장소를 종료하기 전). 서비스가 섰으면 그 `shutdown` 이 레지스트리를 먼저 내린다.
                if ( _service.has_value() )
                    _service->shutdown(); // `initialize` 에서 섰다
                else
                    _receiptRegistry.shutdown();
            }

            void shutdown() override
            {
                // 저장소를 종료하고 남은 완료를 돌린 뒤다 — 레지스트리가 빌려 쓰던 제공자를 내린다.
                _receiptProviders.shutdown();
            }

        private:
            /** @brief 설정 파일을 읽어 실제 영수증 제공자를 만들고 레지스트리에 등록합니다. 파일을 정하지 않았으면 실제 제공자가 없습니다. */
            [[nodiscard]] expected<void> createReceiptProviders( const OnlineServerKitEntry& entry, const OnlineServerKitContext& context, const EconomyKitConfig& kitConfig )
            {
                expected<void> providers = _receiptProviders.initialize( entry, context, kitConfig._receiptProvidersFile, kitConfig._receiptTrustFile );
                if ( providers.has_value() == false )
                    return providers;
                for ( int32 index = 0; index < _receiptProviders.getProviderCount(); ++index )
                {
                    if ( _receiptRegistry.registerValidator( _receiptProviders.getProvider( index ) ) == false )
                        return unexpected( Error{ Error::Type::InvalidArgument, "receipt provider store names must be unique" } );
                }
                return {};
            }

            /** @brief 영수증을 받는 구성이면 원장 분개 보존이 환불 창 이상인지 봅니다(`EconomyStoreLogic::isValidRefundRetention`). */
            [[nodiscard]] static expected<void> validateRefundRetention( const OnlineServerConfig& config, bool bAcceptsReceipts )
            {
                if ( bAcceptsReceipts == false || EconomyStoreLogic::isValidRefundRetention( config._ledgerRetention._expireAfterDays ) )
                    return {};
                return unexpected( Error{ Error::Type::InvalidArgument, "_ledgerRetention is shorter than the store refund window - a late refund could not revoke its grant (raise _expireAfterDays or set 0)" } );
            }

        private:
            shared_ptr<const CurrencyCatalog>                                                                           _pCurrencyCatalog; ///< 공유 캐시의 한 벌
            SharedAssetRef<OfferCatalog>                                                                                _pOfferCatalog;    ///< 공유 캐시의 한 벌
            shared_ptr<const ItemCatalog>                                                                               _pItemCatalog;     ///< 공유 캐시의 한 벌. 설정 `_itemCatalog` 를 비우면 없다
            optional<EconomyLedgerPolicy>                                                                               _ledgerPolicy;     ///< 다른 키트에 내놓는 정책. 위 두 카탈로그를 빌린다
            OnlineProviderGroup<ReceiptProviderConfig>                                                                  _receiptProviders; ///< 레지스트리보다 오래 산다(먼저 선언)
            ReceiptValidatorRegistry                                                                                    _receiptRegistry;
            optional<EconomyService>                                                                                    _service; ///< 지표 레지스트리는 `initialize` 의 문맥에서야 받는다 — 그때 만든다
            AccountDeletionListenerFunction<&EconomyStoreLogic::deleteAccount, IAccountDeletionListener::kFirstVersion> _accountDeletionListener;
        };
    } // namespace

    const OnlineServerKitAutoRegister<EconomyOnlineServerKit> s_economyOnlineServerKitAutoRegister{ OnlineServerKitName::kEconomy };
} // namespace sw
