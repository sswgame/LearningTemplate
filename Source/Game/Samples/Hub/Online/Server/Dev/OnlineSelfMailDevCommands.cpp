/**
 * @file OnlineSelfMailDevCommands.cpp
 * @brief 서버 저장소에 금화 우편을 넣거나(`hub.online.sendmail`) 장비 개체를 발행하는(`hub.online.sendequipment`) 개발 명령과 그 저장소 작업입니다.
 * @details 우편 넣기(`ServiceMailStore`)와 저장소 작업(`ServiceStoreJob`)은 서버 코드라 이 폴더(`Server/Dev/`)에 둔다 — 클라이언트 구성과 배포 구성은 짓지 않아 명령이 없고,
 *          공유 헤더(`HubOnlineFlow.h`)는 저장소 형식을 모른다(프로세스 안 서버도 없으니 쓸 데가 없다). 언리얼에서 서버 전용 치트를 `WITH_SERVER_CODE` 안에 두는 것과 같은 갈림이다.
 *          작업은 저장소가 들고 끝나면 지운다 — 종료 때 기다릴 일이 없는 개발 명령이라 추적기(`ServiceStoreTracker`)를 두지 않는다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/SecureRandom.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Engine/Base/Module/IServerKitLocator.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"

#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDirectory.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerStore.h"
#include "Game/Framework/Runtime/Online/Mail/Server/ServiceMailStore.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceReadSetConnection.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Samples/Hub/Online/Dev/HubOnlineDevContext.h"
#include "Game/Samples/Hub/Online/HubOnlineFlow.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        /** @brief 전용 서버에서 금화 우편을 넣을 때 받는 서버 키트 인터페이스 형식 목록입니다(개발 명령). */
        using OnlineSelfMailKits = ServerKitDependencies<ServerKitRequired<ServiceStore>, ServerKitOptional<IAccountDirectory>>;

        /**
         * @class OnlineSelfMailJob
         * @brief 우편 하나를 저장소 스레드에서 넣고, 끝나면 게임 스레드에서 흐름의 보낸 수를 올리는 저장소 작업입니다.
         */
        class OnlineSelfMailJob final : public ServiceStoreJob
        {
        public:
            OnlineSelfMailJob( HubOnlineFlow& flow, ServiceMailMessage message );

            void complete() override
            {
                if ( _bSent )
                {
                    _pFlow->recordSelfMailSent();
                    SW_LOG_INFO_ID( "Hub.OnlineSelfMailSent", "[Hub] self mail is stored" );
                }
                else if ( isCancelled() == false ) // 종료 중 취소는 오류가 아니다
                {
                    SW_LOG_ERROR_ID( "Hub.OnlineSelfMailFailed", "[Hub] the self mail could not be written to the local server store" );
                }
            }

        private:
            void run( ServiceReadSetConnection& connection ) override
            {
                ServiceTransaction transaction;
                string             mailKey;
                bool               bReplayed = false;
                const bool         bStaged   = ServiceMailStore::stageSend( connection, _message, transaction, mailKey, bReplayed ) == LedgerResult::Ok;
                _bSent                       = ( bStaged && ServiceCommitRunner::commitOnce( connection, transaction ) == ServiceStoreResult::Ok ) ? SW_TRUE : SW_FALSE;
            }

        private:
            ServiceMailMessage _message;
            HubOnlineFlow*     _pFlow;
            uint8              _bSent : 1;
        };

        OnlineSelfMailJob::OnlineSelfMailJob( HubOnlineFlow& flow, ServiceMailMessage message )
            : _message{ std::move( message ) }
            , _pFlow{ &flow }
            , _bSent{ SW_FALSE }
        {
        }

        /** @brief 장비 개체 발행 요청 하나를 저장소 스레드에서 원장에 넣는 작업입니다. */
        class OnlineEquipmentMintJob final : public ServiceStoreJob
        {
        public:
            explicit OnlineEquipmentMintJob( LedgerTransferRequest request )
                : _request{ std::move( request ) }
                , _result{ LedgerResult::Unavailable }
            {
            }

            void complete() override
            {
                if ( _result == LedgerResult::Ok )
                    SW_LOG_INFO_ID( "Hub.OnlineEquipmentSent", "[Hub] equipment is minted into the account" );
                else if ( isCancelled() == false ) // 종료 중 취소는 오류가 아니다
                    SW_LOG_ERROR_ID( "Hub.OnlineEquipmentFailed", "[Hub] the equipment could not be minted: %#", EnumNameCache::getEnumName( _result ) );
            }

        private:
            void run( ServiceReadSetConnection& connection ) override
            {
                LedgerTransferResult result;
                _result = LedgerStore::executeTransfer( connection, _request, result );
            }

        private:
            LedgerTransferRequest _request;
            LedgerResult          _result;
        };

        /** @brief 개발 명령 `hub.online.sendmail` 입니다. 세션과 흐름은 게임 범위에서 찾습니다. */
        struct OnlineSelfMailDevCommandsInternal
        {
            /** @brief 계정 @p accountID 앞으로 금화 우편을 저장소에 맡깁니다. */
            static void submitMail( ServiceStore& store, HubOnlineFlow& flow, const string& currency, AccountID accountID, int64 amount, UnixMilliseconds now )
            {
                StringBuilder<constant::buffer::kMax256> idempotencyKeyBuilder;
                idempotencyKeyBuilder.appendFormat( "hub.selfmail.%#.%#", accountID, now.count() );
                ServiceMailMessage message = ServiceMailStore::makeMintMessage( accountID, idempotencyKeyBuilder.toString(), now ); // 운영 · 보상 우편과 같은 기본 보관 기간을 둔다
                message._listAttachment.push_back( LedgerAssetAmount{ LedgerAssetID::parseOrEmpty( currency ), amount } );
                message._titleKey = "mail.reward";
                // 서버 키트 없이 기반의 우편 표만 써서 금화 우편 하나를 넣는다
                store.submit( make_unique<OnlineSelfMailJob>( flow, std::move( message ) ) );
            }

            /** @brief 이 프로세스 안에 세운 서버의 저장소에 로그인한 계정 앞으로 @p currency 우편을 넣습니다. @return 안에 세운 서버가 없거나 로그인 전이면 false 입니다. */
            static bool sendOnLocalServer( OnlineSessionSubsystem& session, HubOnlineFlow& flow, const string& currency, int64 amount, UnixMilliseconds now )
            {
                ServiceStore* const  pStore  = session.findLocalServerStore();
                const AccountClient& account = session.get<AccountClient>();
                if ( pStore == nullptr || account.isLoggedIn() == false )
                    return false;
                submitMail( *pStore, flow, currency, account.getIdentity()._accountID, amount, now );
                return true;
            }

            /** @brief 이 전용 서버에 접속한 계정 @p displayName 앞으로 금화 우편을 넣습니다(운영 콘솔 — 개발 서버만 개발 명령을 받는다). @return 온라인 조립이 없거나 그 이름이 접속해 있지 않으면 false 입니다. */
            static bool sendOnDedicatedServer( HubOnlineFlow& flow, const string& currency, string_view displayName, int64 amount, UnixMilliseconds now )
            {
                const optional<OnlineSelfMailKits> kits       = OnlineSelfMailKits::resolve( GameInstanceSubsystem::findSubsystem<IServerKitLocator>() );
                IAccountDirectory* const           pDirectory = kits.has_value() ? kits->find<IAccountDirectory>() : nullptr;
                AccountIdentity                    identity;
                if ( pDirectory == nullptr || pDirectory->tryGetIdentityByDisplayName( displayName, identity ) == false )
                    return false;
                submitMail( kits->get<ServiceStore>(), flow, currency, identity._accountID, amount, now );
                return true;
            }

            static DevCommandResult runSendMail( const vector<string>& listArgument )
            {
                int32 amount = 0;
                if ( DevCommandRegistrySubsystem::readIntArgument( listArgument[0], 1, MathUtil::kMaxInt32, amount ) == false )
                    return DevCommandFailure::invalidArguments();
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( HubOnlineDevContext::tryGetContext( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
                const string& currency = pSession->getGameSettings()._onlineSoftCurrency;
                if ( HubOnlineFlow::validateSetting( currency, "onlineSoftCurrency" ) == false )
                    return DevCommandFailure::make( "hub.online.sendmail: the game setting onlineSoftCurrency is empty" );
                const UnixMilliseconds now   = DeterministicRunUtil::nowUnixMilliseconds();
                const bool             bSent = listArgument.size() == 2 ? sendOnDedicatedServer( *pFlow, currency, listArgument[1], amount, now ) : sendOnLocalServer( *pSession, *pFlow, currency, amount, now );
                if ( bSent == false )
                    return DevCommandFailure::make( "hub.online: needs the in-process server and a login, or a dedicated server and the name of an online account" );
                return DevCommandReply::ok( "hub.online: mail queued" );
            }

            /** @brief `<정의>:<강화>:<끼운 것,… | ->:<free | bound>` 를 읽어 새 개체 하나를 발행 요청에 싣습니다. */
            [[nodiscard]] static bool tryAddEquipment( string_view text, const LedgerHolder& account, LedgerTransferRequest& inoutRequest )
            {
                vector<string_view> listColumn;
                StringUtil::forEachToken( text, ":", [&listColumn]( string_view field )
                { listColumn.push_back( field ); } );
                if ( listColumn.size() != 4 )
                    return false;
                const bool bBound = listColumn[3] == "bound";
                if ( bBound == false && listColumn[3] != "free" )
                    return false;
                LedgerItem item;
                if ( StringUtil::parseInt( listColumn[1], item._state._enhanceLevel ) == false )
                    return false;
                if ( listColumn[2] != "-" )
                {
                    bool bAllItems = true;
                    StringUtil::forEachToken( listColumn[2], ",", [&item, &bAllItems]( string_view socketed )
                    {
                        const optional<LedgerAssetID> socketedID = LedgerAssetID::make( LedgerAssetType::Item, socketed );
                        if ( socketedID.has_value() )
                            item._state._listSocketed.push_back( *socketedID );
                        else
                            bAllItems = false;
                    } );
                    if ( bAllItems == false )
                        return false;
                }
                item._state._bBound                   = bBound ? SW_TRUE : SW_FALSE;
                const optional<LedgerAssetID> assetID = LedgerAssetID::makeItemInstance( listColumn[0], SecureRandom::nextUint64() );
                if ( assetID.has_value() == false || item._state.isValid() == false )
                    return false;
                item._assetID = *assetID;
                inoutRequest.addPosting( LedgerHolder::makeMint(), account, *assetID, 1 );
                inoutRequest._listMintItem.push_back( std::move( item ) );
                return true;
            }

            /**
             * @brief `hub.online.sendequipment` 입니다. 전용 서버에 접속한 계정에 장비 개체를 발행합니다.
             * @details 운영자가 쓰는 개발 명령이라 정의 · 끼운 것을 아이템 카탈로그와 견주지 않는다(원장 글자 · 범위 규칙만 본다).
             */
            static DevCommandResult runSendEquipment( const vector<string>& listArgument )
            {
                const optional<OnlineSelfMailKits> kits       = OnlineSelfMailKits::resolve( GameInstanceSubsystem::findSubsystem<IServerKitLocator>() );
                IAccountDirectory* const           pDirectory = kits.has_value() ? kits->find<IAccountDirectory>() : nullptr;
                AccountIdentity                    identity;
                if ( pDirectory == nullptr || pDirectory->tryGetIdentityByDisplayName( listArgument[0], identity ) == false )
                    return DevCommandFailure::make( "hub.online.sendequipment: needs a dedicated server and the name of an online account" );

                LedgerTransferRequest request = LedgerTransferRequest::makeWithoutPolicy();
                const LedgerHolder    account = LedgerHolder::makeAccount( identity._accountID );
                for ( size_t i = 1; i < listArgument.size(); ++i )
                {
                    if ( tryAddEquipment( listArgument[i], account, request ) == false )
                        return DevCommandFailure::invalidArguments();
                }
                if ( request._listMintItem.empty() )
                    return DevCommandFailure::invalidArguments();
                // 개체 id 가 새 난수라 그 16 진이 요청마다 다른 분개 토큰이다
                if ( LedgerJournalKey::tryMakeFromToken( "hub.dev", request._listMintItem.front()._assetID.getName(), request._journalKey ) == false )
                    return DevCommandFailure::invalidArguments();
                request._reason = "admin.grant";
                request._time   = DeterministicRunUtil::nowUnixMilliseconds();
                kits->get<ServiceStore>().submit( make_unique<OnlineEquipmentMintJob>( std::move( request ) ) );
                return DevCommandReply::ok( "hub.online: equipment queued" );
            }

            /** @brief `hub.online.sendasset` 입니다. 게임 설정의 화폐가 아닌 자산(유료 젬)을 시나리오가 받는 길입니다. */
            static DevCommandResult runSendAsset( const vector<string>& listArgument )
            {
                int32                         amount = 0;
                const optional<LedgerAssetID> asset  = LedgerAssetID::tryParse( listArgument[0] );
                if ( asset.has_value() == false || DevCommandRegistrySubsystem::readIntArgument( listArgument[1], 1, MathUtil::kMaxInt32, amount ) == false )
                    return DevCommandFailure::invalidArguments();
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( HubOnlineDevContext::tryGetContext( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
                if ( sendOnLocalServer( *pSession, *pFlow, listArgument[0], amount, DeterministicRunUtil::nowUnixMilliseconds() ) == false )
                    return DevCommandFailure::make( "hub.online.sendasset: needs the in-process server and a login" );
                return DevCommandReply::ok( "hub.online: mail queued" );
            }
        };
    } // namespace

    SW_DEV_COMMAND( HubOnlineSendMail, "hub.online.sendmail", "hub.online.sendmail <amount> [<display name>]", "Write a gold mail for the logged-in account into the in-process server's store, or on a dedicated server for an online account", &OnlineSelfMailDevCommandsInternal::runSendMail );
    SW_DEV_COMMAND( HubOnlineSendAsset, "hub.online.sendasset", "hub.online.sendasset <currency id> <amount>", "Write a mail of any currency for the logged-in account into the in-process server's store", &OnlineSelfMailDevCommandsInternal::runSendAsset );
    SW_DEV_COMMAND( HubOnlineSendEquipment, "hub.online.sendequipment", "hub.online.sendequipment <display name> <spec> [spec]", "Mint equipment (definition:enhance:sockets|-:free|bound) for an online account of this dedicated server", &OnlineSelfMailDevCommandsInternal::runSendEquipment );
} // namespace sw
