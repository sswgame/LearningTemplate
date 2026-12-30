#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Kits/Feature/Online/Chat/Server/ChatKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/Chat/Server/ChatLogic.h"
#include "Game/Framework/Kits/Feature/Online/Chat/Server/ChatService.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/AccountPresence.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IGroupChannelMembership.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ServiceIdempotency.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountBlockList.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDeletionListener.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDirectory.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"

#include "sw/config/ScriptReadMembers/ChatKitConfig.gen.h" // 스크립트가 쓰는 멤버 이름을 바꾸면 여기서 컴파일이 멈춘다
#include "sw/config/ScriptReadMembers/ChatWordFilter.gen.h"

// 채팅 키트의 서버 조립 — 채팅 서비스와 바인딩을 만든다. 표시 이름과 접속 여부는 계정 키트(필수), 다른 서버 귓속말은 접속 상태, 차단은 친구 키트의 차단 목록을 받는다.
// 길드와 파티 채널의 멤버 창(`IGroupChannelMembership`)을 문맥에 내놓는다. 친구 키트(길드)와 매칭 키트(파티)가 자기 이벤트에서 부른다.
// 설정은 `ChatKitConfig` 이다.

namespace sw
{
    namespace
    {
        /** @brief 그룹 채널 멤버 창입니다. 채팅 서비스가 시작하기 전과 내린 뒤에는 무시합니다. */
        class ChatGroupChannels final : public IGroupChannelMembership
        {
        public:
            ChatGroupChannels()
                : _pService{ nullptr }
            {
            }

            void setService( ChatLogic* pService ) { _pService = pService; }

            void addGroupMember( GroupChannelType type, uint64 groupID, AccountID accountID, UnixMilliseconds now ) override
            {
                if ( _pService == nullptr )
                    return;
                const string            channelID = makeChannelID( type, groupID );
                const ChatServiceResult result    = _pService->addMember( accountID, channelID, now );
                // 이 서버에 접속하지 않은 길드원은 들어올 때 길드가 다시 넣는다(`GuildLogic::Event::Type::MemberAttached`) — 접속하지 않은 신청자를 승인하는 보통 일이다.
                const bool bAddedOnAttach = type == GroupChannelType::Guild && result == ChatResult::TargetOffline;
                if ( result != ChatResult::Ok && bAddedOnAttach == false )
                {
                    SW_LOG_WARNING_ID( "ChatOnlineServerKit.ChatAccountNotAdded", "Chat: account %# was not added to %# (result %#, error %#)", accountID, channelID.c_str(), static_cast<int32>( result._result ),
                                       static_cast<int32>( result._errorCode ) );
                }
            }

            void removeGroupMember( GroupChannelType type, uint64 groupID, AccountID accountID ) override
            {
                if ( _pService != nullptr )
                    _pService->removeGroupMember( accountID, makeChannelID( type, groupID ) ); // 그 계정이 다른 서버에 접속해 있어도 빠진다
            }

            void invalidateSanctionCache( AccountID accountID ) override
            {
                if ( _pService != nullptr )
                    _pService->invalidateSanctionCache( accountID );
            }

        private:
            static string makeChannelID( GroupChannelType type, uint64 groupID )
            {
                switch ( type )
                {
                    case GroupChannelType::Guild:
                        return ChatChannelID::makeGuild( groupID );
                    case GroupChannelType::Party:
                        return ChatChannelID::makeParty( groupID );
                    case GroupChannelType::Channel:
                        return ChatChannelID::makeChannel( groupID );
                }
                return {};
            }

            ChatLogic* _pService;
        };

        /**
         * @class ChatOnlineServerKit
         * @brief 채팅 키트의 서버 조립입니다.
         */
        class ChatOnlineServerKit final : public OnlineServerKit<OnlineKitRequired<IAccountDirectory>, OnlineKitOptional<const IAccountBlockList, AccountPresence>>
        {
        public:
            ChatOnlineServerKit()
                : _logic{}
                , _service{}
                , _groupChannels{}
                , _settings{}
                , _accountDeletionListener{ &_logic }
            {
            }

            [[nodiscard]] expected<void> initialize( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, const Dependencies& ) override
            {
                ChatKitConfig  kitConfig;
                expected<void> result = entry.readSettings( kitConfig );
                if ( result.has_value() == false )
                    return result;
                const expected<optional<AbsolutePath>> bannedWordsPath = entry.resolveFile( kitConfig._bannedWordsFile, "_bannedWordsFile" );
                if ( bannedWordsPath.has_value() == false )
                    return unexpected( bannedWordsPath.error() );
                const expected<optional<AbsolutePath>> ignoredCharactersPath = entry.resolveFile( kitConfig._ignoredCharactersFile, "_ignoredCharactersFile" );
                if ( ignoredCharactersPath.has_value() == false )
                    return unexpected( ignoredCharactersPath.error() );
                _settings._bannedWordsPath               = bannedWordsPath->value_or( AbsolutePath{} );
                _settings._ignoredCharactersPath         = ignoredCharactersPath->value_or( AbsolutePath{} );
                static_cast<ChatKitConfig&>( _settings ) = kitConfig;
                _settings._backfillRollout               = context._pConfig->getBackfillRollout();
                // 멤버 창은 친구와 매칭 키트가 `start` 에서 읽는다. 부르는 것은 모든 키트가 시작한 뒤다.
                return registerServerService( context, entry, &_service )
                    .and_then( [&]
                { return exposeInterface<IGroupChannelMembership>( context, entry, _groupChannels ); } )
                    .and_then( [&]
                { return addTTLRule( context, entry, ChatLogic::makeTTLRule( kitConfig._historyTTL.getExpireAfter() ), kitConfig._historyTTL ); } )
                    .and_then( [&]
                { return addTTLRule( context, entry, ChatLogic::makeSenderTTLRule( kitConfig._historyTTL.getExpireAfter() ), kitConfig._historyTTL ); } )
                    .and_then( [&]
                { return addTTLRule( context, entry, ChatLogic::makeWhisperParticipantTTLRule( kitConfig._historyTTL.getExpireAfter() ), kitConfig._historyTTL ); } )
                    .and_then( [&]
                { return ServiceIdempotency::addTTLRule( context, entry ); } );
            }

            expected<void> start( OnlineServerKitContext& context, const Dependencies& interfaces, const UnorderedDependencies& ) override
            {
                ChatLogic::Dependencies dependencies;
                dependencies._pStore     = context._pStore;
                dependencies._pBus       = context._pBus;
                dependencies._pPresence  = interfaces.find<AccountPresence>();
                dependencies._pDirectory = &interfaces.get<IAccountDirectory>();       // 필수 키트라 정렬이 없으면 기동 오류로 막았다
                dependencies._pBlockList = interfaces.find<const IAccountBlockList>(); // 친구 키트가 없으면 차단을 쓰지 않는다
                dependencies._pScheduler = context._pScheduler;
                dependencies._pRouter    = context._pRouter; // 런타임 호스트는 캐시가 늘 있다(없는 구성은 로컬 메모리 캐시). 없으면 initialize 가 거절한다
                dependencies._serverID   = context._serverID;
                if ( _logic.initialize( dependencies, _settings ) == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "the chat service refused its dependencies" } );
                _service.initialize( &_logic, context._metricRegistry );
                _groupChannels.setService( &_logic );
                return {};
            }

            /** @brief 탈퇴한 계정이 보낸 기록과 그 계정이 참여자인 귓속말 채널(참여자 색인)을 지우고, 아직 쓰지 않은 그 계정의 기록을 대기열에서 뺀다(`ChatLogic::deleteAccountWithQueue`). */
            const IAccountDeletionListener* getAccountDeletionListener() const override { return &_accountDeletionListener; }

            /** @brief 종료 드레인이 기다릴 진행 중인 일 — 저장소에 맡긴 채팅 기록 · 접속 상태 조회. */
            int32 getOpenJobCount() const override { return _logic.getPendingCount(); }

            void stop() override
            {
                if ( isStarted() == false )
                    return;
                _groupChannels.setService( nullptr );
                _service.shutdown();
                _logic.shutdown();
            }

        private:
            ChatLogic                                                                                                                _logic;
            ChatService                                                                                                              _service;
            ChatGroupChannels                                                                                                        _groupChannels;
            ChatLogic::Desc                                                                                                          _settings;
            AccountDeletionListenerMember<ChatLogic, &ChatLogic::deleteAccountWithQueue, ChatLogic::kAccountDeletionListenerVersion> _accountDeletionListener;
        };
    } // namespace

    const OnlineServerKitAutoRegister<ChatOnlineServerKit> s_chatOnlineServerKitAutoRegister{ OnlineServerKitName::kChat };
} // namespace sw
