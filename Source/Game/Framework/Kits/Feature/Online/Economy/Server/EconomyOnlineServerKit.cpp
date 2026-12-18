#include "pch.h"

#include "Engine/Asset/Cache/SharedAssetRef.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/CurrencyCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/OfferCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyDevExtension.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyService.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyStoreLogic.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/IReceiptValidator.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/ReceiptProviderConfig.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/AccountPresence.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderGroup.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountExternalLinks.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAfterDeleteAccount.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"

#include "Foundation/Network/DevOnlineExtension.h"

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
        class EconomyOnlineServerKit final : public OnlineServerKit<OnlineKitRequired<>, OnlineKitOptional<AccountPresence, const IAccountExternalLinks>>
        {
        public:
            EconomyOnlineServerKit()
                : _pCurrencyCatalog{}
                , _pOfferCatalog{}
                , _pItemCatalog{}
                , _pFakeValidator{}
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
                const expected<optional<AbsolutePath>> providersFile = entry.resolveFile( kitConfig._receiptProvidersFile, "_receiptProvidersFile" );
                if ( providersFile.has_value() == false )
                    return unexpected( providersFile.error() );
                const expected<optional<AbsolutePath>> trustFile = entry.resolveFile( kitConfig._receiptTrustFile, "_receiptTrustFile" );
                if ( trustFile.has_value() == false )
                    return unexpected( trustFile.error() );
                const string& currencyPath = kitConfig._currencyCatalog.path();
                const string& offerPath    = kitConfig._offerCatalog.path();
                _pCurrencyCatalog          = SharedAssetCache<CurrencyCatalog>::acquire( currencyPath ).snapshot();
                if ( _pCurrencyCatalog == nullptr )
                    return unexpected( Error{ ErrorKind::NotFound, "the currency catalog could not be read", currencyPath } );
                _pOfferCatalog = SharedAssetCache<OfferCatalog>::acquire( offerPath );
                if ( _pOfferCatalog == nullptr )
                    return unexpected( Error{ ErrorKind::NotFound, "the offer catalog could not be read", offerPath } );
                if ( kitConfig._itemCatalog.empty() == false )
                {
                    const string& itemPath = kitConfig._itemCatalog.path();
                    _pItemCatalog          = SharedAssetCache<ItemCatalog>::acquire( itemPath ).snapshot();
                    if ( _pItemCatalog == nullptr )
                        return unexpected( Error{ ErrorKind::NotFound, "the item catalog could not be read", itemPath } );
                }
                const optional<string> undefinedAsset = _pOfferCatalog.snapshot()->findUndefinedAsset( *_pCurrencyCatalog, _pItemCatalog.get() );
                if ( undefinedAsset.has_value() )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "an offer uses an asset the currency or item catalog does not define (item grants need _itemCatalog)", *undefinedAsset } );
                if ( kitConfig._bFakeReceipts )
                {
                    expected<void> fake = registerFakeReceipts();
                    if ( fake.has_value() == false )
                        return fake;
                }
                // 여기부터 실패하면 세운 것을 스스로 내린다 — 초기화에 실패한 키트는 stop · shutdown 을 받지 않는다.
                expected<void> providers = createReceiptProviders( *providersFile, *trustFile, context ).and_then( [&]
                { return validateRefundRetention( *context._pConfig, kitConfig._bFakeReceipts || _receiptProviders.getProviderCount() > 0 ); } );
                if ( providers.has_value() == false )
                {
                    _receiptRegistry.shutdown();
                    shutdown();
                    return providers;
                }
                EconomyServiceDesc settings;
                settings._pCurrencyCatalog              = _pCurrencyCatalog.get();
                settings._pOfferCatalog                 = _pOfferCatalog;
                settings._pItemCatalog                  = _pItemCatalog.get();
                settings._pReceiptRegistry              = &_receiptRegistry;
                settings._pScheduler                    = context._pScheduler;                            // 원장 보존 검사를 매일 서버 하나가 돌린다
                settings._pPresence                     = interfaces.find<AccountPresence>();             // 계정 키트(다른 서버에 붙은 계정에 잔액 변경 알림을 중계). 선택 의존이라 먼저 섰다
                settings._pExternalLinks                = interfaces.find<const IAccountExternalLinks>(); // 계정 키트(영수증 구매자를 외부 로그인으로 묶는 제공자가 쓴다 — 그런 제공자가 있는데 없으면 서비스가 거절한다)
                static_cast<EconomyPolicy&>( settings ) = kitConfig._policy;
                settings._bAcceptSandboxReceipts        = kitConfig._bAcceptSandboxReceipts ? SW_TRUE : SW_FALSE;
                settings._refundRecovery                = kitConfig._refundRecovery;
                EconomyService& service                 = _service.emplace( context._metricRegistry );
                if ( service.initialize( *context._pStore, settings ) == false )
                {
                    _receiptRegistry.shutdown();
                    shutdown();
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the economy service refused its settings (see the error above)" } );
                }
                // 원장 정책은 우편함 · GM · 거래가, 잔액 변경 알림은 GM 키트가 지급 · 회수 뒤에 쓴다.
                expected<void> exposed = registerServerService( context, entry, &service )
                                             .and_then( [&]
                { return exposeInterface<const ILedgerPolicy>( context, entry, _pCurrencyCatalog->getLedgerPolicy() ); } )
                                             .and_then( [&]
                { return exposeInterface<IBalanceChangedListener>( context, entry, service.getBalanceNotification() ); } );
                if ( exposed.has_value() == false )
                {
                    stop();
                    shutdown();
                }
                return exposed;
            }

            expected<void> start( OnlineServerKitContext& context, const Dependencies&, const UnorderedDependencies& ) override
            {
                if ( context._pRouter == nullptr )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the economy kit needs a cache (per-account receipt redeem window across servers)" } );
                _service->attachCache( *context._pRouter ); // 호스트가 선 뒤에야 라우터가 있다. 서비스는 `initialize` 에서 섰다
                return {};
            }

            /** @brief 탈퇴한 계정의 구매 수를 지운다(`EconomyStoreLogic::deleteAccount`) — 잔액은 탈퇴 정리가 원장에서 소각한다. */
            const IAfterDeleteAccount* getAfterDeleteAccount() const override { return &_afterDeleteAccount; }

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
            [[nodiscard]] expected<void> createReceiptProviders( const optional<AbsolutePath>& providersFile, const optional<AbsolutePath>& trustFile, const OnlineServerKitContext& context )
            {
                HTTP2ConnectionDesc http2Settings;
                http2Settings._maxControlRepliesPerSecond = context._pConfig->_maxHTTP2ControlRepliesPerSecond;
                expected<void> providers                  = _receiptProviders.initialize( providersFile, trustFile, context._clock, http2Settings );
                if ( providers.has_value() == false )
                    return providers;
                for ( int32 index = 0; index < _receiptProviders.getProviderCount(); ++index )
                {
                    if ( _receiptRegistry.registerValidator( _receiptProviders.getProvider( index ) ) == false )
                        return unexpected( Error{ ErrorKind::InvalidArgument, "receipt provider store names must be unique" } );
                }
                return {};
            }

            /** @brief 영수증을 받는 구성이면 원장 분개 보존이 환불 창 이상인지 봅니다(`EconomyStoreLogic::isValidRefundRetention`). */
            [[nodiscard]] static expected<void> validateRefundRetention( const OnlineServerConfig& config, bool bAcceptsReceipts )
            {
                if ( bAcceptsReceipts == false || EconomyStoreLogic::isValidRefundRetention( config._ledgerRetention._expireAfterDays ) )
                    return {};
                return unexpected( Error{ ErrorKind::InvalidArgument, "_ledgerRetention is shorter than the store refund window - a late refund could not revoke its grant (raise _expireAfterDays or set 0)" } );
            }

            /** @brief 설정 `_bFakeReceipts` 의 가짜 스토어를 레지스트리에 올립니다(DevOnline 단위가 만든다 — 그 단위가 없는 구성은 거절한다). */
            [[nodiscard]] expected<void> registerFakeReceipts()
            {
                const expected<const EconomyDevExtension*> devExtension = DevOnlineExtension<EconomyDevExtension>::require();
                if ( devExtension.has_value() == false )
                    return unexpected( devExtension.error() );
                _pFakeValidator = ( *devExtension )->_pCreateFakeReceiptValidator();
                if ( _receiptRegistry.registerValidator( _pFakeValidator.get() ) )
                    return {};
                return unexpected( Error{ ErrorKind::InvalidArgument, "the fake receipt validator could not be registered" } );
            }

        private:
            shared_ptr<const CurrencyCatalog>                                                                 _pCurrencyCatalog; ///< 공유 캐시의 한 벌
            SharedAssetRef<OfferCatalog>                                                                      _pOfferCatalog;    ///< 공유 캐시의 한 벌
            shared_ptr<const ItemCatalog>                                                                     _pItemCatalog;     ///< 공유 캐시의 한 벌. 설정 `_itemCatalog` 를 비우면 없다
            unique_ptr<IReceiptValidator>                                                                     _pFakeValidator;   ///< `_bFakeReceipts` 의 가짜 스토어(DevOnline 단위가 만든다). 레지스트리보다 오래 산다(먼저 선언)
            OnlineProviderGroup<ReceiptProviderConfig>                                                        _receiptProviders; ///< 레지스트리보다 오래 산다(먼저 선언)
            ReceiptValidatorRegistry                                                                          _receiptRegistry;
            optional<EconomyService>                                                                          _service; ///< 지표 레지스트리는 `initialize` 의 문맥에서야 받는다 — 그때 만든다
            AfterDeleteAccountFunction<&EconomyStoreLogic::deleteAccount, IAfterDeleteAccount::kFirstVersion> _afterDeleteAccount;
        };
    } // namespace
} // namespace sw

namespace sw
{
    SW_REGISTER_ONLINE_SERVER_KIT( EconomyOnlineServerKit, OnlineServerKitName::kEconomy );
} // namespace sw
