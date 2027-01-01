// ChatLogicTest — 채팅 로직(메모리 저장소 + 프로세스 안 버스): 채널 들어가기 · 나오기 · 구독, 말하기 전달 · 되울림, 제재 첫 읽기와 대기, 도배 · 금칙어, 차단, 귓속말(이 서버 · 다른 서버),
// 버스로 온 메시지, 기록 쓰기 · 읽기 · 커서 · 보존, 신고. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/Duration.h"
#include "Core/Time/Clock.h"
#include "Core/Time/TimePointFwd.h"

#include "Engine/Diagnostics/Observability/MetricRegistry.h"

#include "Game/Framework/Kits/Feature/Online/Chat/Runtime/ChatProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Chat/Server/ChatKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/Chat/Server/ChatLogic.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/AccountPresence.h"
#include "Game/Framework/Runtime/Online/Bus/Server/LocalServerBus.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBus.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBusTopic.h"
#include "Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouter.h"
#include "Game/Framework/Runtime/Online/Cache/Server/MemoryCacheStore.h"
#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDeletionListener.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDirectory.h"
#include "Game/Framework/Runtime/Online/Report/Server/ServiceReportStore.h"
#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanctionStore.h"
#include "Game/Framework/Runtime/Online/Scheduler/Server/ServiceScheduler.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceBackfillRecord.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Kits/Feature/Online/OnlineCore/Server/ServiceIdempotencyTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Cache/Server/MemoryCacheFixture.h"
#include "Unit/Game/Framework/Runtime/Online/Identity/Server/FakeAccountBlockList.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineCompletionTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/MemoryServiceDatabaseTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/ServiceStoreEntryTestUtil.h"

SW_TEST_FILE_BEGIN( TestChatLogic )

using namespace sw;

namespace
{
    /** @struct ChatLogicTestAccess @brief `ChatLogic` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ChatLogicTestAccess
    {
        static constexpr const utf8* kMapChannelToMemberField     = "_mapChannelToMember";
        static constexpr const utf8* kDeleteAccount               = "deleteAccount";
        static constexpr const utf8* kBackfillWhisperParticipants = "backfillWhisperParticipants";

        static int32 getLocalMemberCount( const ChatLogic& self, string_view channelID )
        {
            const auto channelIt = ContainerUtil::find( test::ReflectedFieldRead::readReference<unordered_map<string, unordered_set<AccountID>>>( self, kMapChannelToMemberField ), channelID );
            return channelIt != test::ReflectedFieldRead::readReference<unordered_map<string, unordered_set<AccountID>>>( self, kMapChannelToMemberField ).end() ? static_cast<int32>( channelIt->second.size() ) : 0;
        }
        static ServiceStoreResult deleteAccount( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds now ) { return test::ReflectedMethod<ServiceStoreResult( IServiceStoreConnection&, AccountID, UnixMilliseconds )>::callStatic<ChatLogic>( kDeleteAccount, connection, accountID, now ); }
        static ServiceStoreResult backfillWhisperParticipants( IServiceStoreConnection& connection, Duration rollout, UnixMilliseconds now, ServiceBackfillReport& outReport ) { return test::ReflectedMethod<ServiceStoreResult( IServiceStoreConnection&, Duration, UnixMilliseconds, ServiceBackfillReport& )>::callStatic<ChatLogic>( kBackfillWhisperParticipants, connection, rollout, now, outReport ); }
    };

    constexpr AccountID        kAlice = 11;
    constexpr AccountID        kBob   = 12;
    constexpr AccountID        kCarol = 13;
    constexpr UnixMilliseconds kNow{ 1700000000000ll };
    constexpr int32            kChannelLimit = 16;                             ///< 서버 설정 `_maxChannelPerMember` 와 같은 값
    constexpr Duration         kChatDay      = Duration::fromSeconds( 86400 ); ///< 기록 TTL 색인의 날짜 폭과 같다
    constexpr uint64           kServerA      = 1;
    constexpr uint64           kServerB      = 2;
    constexpr const utf8*      kWorld        = "world.kr";

    /** @brief 접속한 계정을 손으로 넣는 디렉터리입니다. */
    class FakeDirectory final : public IAccountDirectory
    {
    public:
        vector<AccountID> _listOnline{};

        bool tryGetIdentity( AccountID accountID, AccountIdentity& outIdentity ) const override
        {
            if ( isAccountOnline( accountID ) == false )
                return false;
            outIdentity._accountID = accountID;
            StringBuilder<constant::buffer::kMax32> displayName;
            displayName.appendFormat( "user%#", accountID );
            outIdentity._displayName = displayName.toString();
            return true;
        }
        bool tryGetIdentityByDisplayName( string_view /*displayName*/, AccountIdentity& /*outIdentity*/ ) const override { return false; }
        bool isAccountOnline( AccountID accountID ) const override { return VectorUtil::contains( _listOnline, accountID ); }
    };

    /** @brief 찾기를 쌓아 두고 손으로 답하는 접속 상태입니다. */
    class FakePresence final : public AccountPresence
    {
    public:
        struct Find
        {
            AccountPresenceDelegate _onFound{};
            uint64                  _requestID{ 0 };
        };

        vector<Find> _listFind{};
        uint64       _nextRequestID{ 1 };

        uint64 submitFindByDisplayName( string_view /*displayName*/, const AccountPresenceDelegate& /*onFound*/, const Subscription& /*owner*/ ) override { return 0; }
        uint64 submitFindByAccount( AccountID /*accountID*/, const AccountPresenceDelegate& onFound, const Subscription& /*owner*/ ) override
        {
            _listFind.push_back( Find{ onFound, _nextRequestID } );
            return _nextRequestID++;
        }
        bool relayRemotePush( const OnlinePushRelay& /*relay*/ ) override { return false; }

        /** @brief 맨 앞 찾기에 서버 @p serverID 로 답합니다(0 이면 접속해 있지 않음). */
        void answer( uint64 serverID ) { answerWith( serverID, serverID == 0 ? ReadResult::Missing : ReadResult::Read ); }
        /** @brief 맨 앞 찾기를 실패(캐시 장애)로 답합니다. */
        void fail() { answerWith( 0, ReadResult::Invalid ); }

    private:
        void answerWith( uint64 serverID, ReadResult read )
        {
            const Find find = _listFind.front();
            _listFind.erase( _listFind.begin() );
            AccountPresenceResult result;
            result._requestID = find._requestID;
            result._serverID  = serverID;
            result._read      = read;
            find._onFound( result );
        }

    protected:
        void releaseSubscription( uint64 /*id*/ ) override {}
    };

    /**
     * @brief 도배 · 신고 한도를 채운 설정입니다 — 한도는 필수라 빈 설정은 서지 않는다. 버스트는 운영 견본(`Hub.online.json`)의 두 배라 서버 전체 창이
     *        계정마다 보내기 5 번 · 신고 3 번이다. 시계를 밀지 않으므로 테스트 하나가 한 계정으로 쓸 수 있는 몫이다.
     */
    ChatLogic::Desc makeChatSettings()
    {
        ChatLogic::Desc settings;
        settings._spam._refillInterval    = Duration::fromMilliseconds( 1000 );
        settings._spam._repeatSpan        = Duration::fromMilliseconds( 10000 );
        settings._spam._burstCount        = 10;
        settings._spam._maxRepeatCount    = 2;
        settings._maxChannelPerMember     = kChannelLimit;
        settings._reportContextCount      = 10;
        settings._reportBurst             = 6;
        settings._reportRefillInterval    = Duration::fromMilliseconds( 60000 );
        settings._sanctionCache           = Duration::fromMilliseconds( 60000 );
        settings._maxQueuedHistory        = 4096;
        settings._maxPendingSendPerMember = 4;
        settings._pendingSendRetryAfter   = Duration::fromMilliseconds( 1000 );
        return settings;
    }

    /** @brief 받는 사람 하나 몫으로 펼친 전달입니다. 단언이 받는 사람 차례대로 본다. */
    struct ChatTestDelivery
    {
        ChatMessage _message{};
        AccountID   _recipientID{ kInvalidAccountID };
    };

    /** @brief 서버 하나입니다. 영속 데이터와 버스 허브는 빌립니다. */
    struct ChatFixture
    {
        MetricRegistry             _metricRegistry;
        ServerBusReadLog           _busReadLog{ _metricRegistry };
        MemoryServiceStore         _store;
        ServiceScheduler           _scheduler;
        FakeDirectory              _directory;
        test::FakeAccountBlockList _policy; ///< (받는 사람, 보낸 사람) 차단 쌍. 채팅은 저장소 읽기를 쓰지 않는다
        FakePresence               _presence;
        test::MemoryCacheFixture   _cache;
        unique_ptr<LocalServerBus> _transport;
        unique_ptr<ServerBus>      _bus;
        ChatLogic                  _service;
        uint64                     _nextTag{ 1 };

        ChatFixture( MemoryServiceDatabase& database, LocalServerBusBroker* pBroker, uint64 serverID, ChatLogic::Desc settings = makeChatSettings() )
            : _store{ &database }
            , _scheduler{}
            , _directory{}
            , _policy{}
            , _presence{}
            , _cache{}
            , _transport{}
            , _bus{}
            , _service{}
        {
            _scheduler.initialize( _store, serverID );
            ChatLogic::Dependencies dependencies;
            dependencies._pStore     = &_store;
            dependencies._pDirectory = &_directory;
            dependencies._pBlockList = &_policy;
            dependencies._pScheduler = &_scheduler;
            dependencies._pRouter    = &_cache._router;
            dependencies._serverID   = serverID;
            if ( pBroker != nullptr )
            {
                _transport              = make_unique<LocalServerBus>( pBroker, serverID );
                _bus                    = make_unique<ServerBus>( *_transport, _busReadLog );
                dependencies._pBus      = _bus.get();
                dependencies._pPresence = &_presence;
            }
            settings._ignoredCharactersPath = ProcessRoots::get()._project.join( "Config/Server/Online/ChatIgnoredCharacters.txt" );
            SW_EXPECT_TRUE( _service.initialize( dependencies, settings ) );
            _directory._listOnline = vector<AccountID>{ kAlice, kBob, kCarol };
        }

        void poll( UnixMilliseconds now = kNow )
        {
            while ( true )
            {
                int32 job = _store.pollCompletions();
                job += _cache._router.poll(); // 말하기 · 신고의 한도 셈이 끝나면 처리가 이어진다
                if ( _transport != nullptr )
                {
                    vector<ServerBusTopicChange> listChange;
                    _service.pollBusTopicChanges( listChange );
                    for ( const ServerBusTopicChange& change : listChange )
                    {
                        if ( change._bSubscribe == SW_TRUE )
                            _transport->subscribe( change._topic );
                        else
                            _transport->unsubscribe( change._topic );
                    }
                    vector<ServerBusMessage> listMessage;
                    job += _transport->pollMessages( listMessage );
                    for ( const ServerBusMessage& message : listMessage )
                    {
                        _service.handleBusMessage( *_bus, message );
                    }
                }
                if ( job == 0 )
                    break;
            }
            (void)now;
        }

        /** @brief 저장 시간이 된 기록을 씁니다. */
        void flush( UnixMilliseconds now = kNow )
        {
            _service.update( now );
            poll();
        }

        ChatCompletion take( uint64 tag )
        {
            poll();
            return test::OnlineCompletionTestUtil::takeSingle<ChatCompletion>( _service, tag );
        }

        ChatServiceResult join( AccountID accountID, string_view channelID = kWorld )
        {
            const uint64 tag = _nextTag++;
            _service.joinChannel( accountID, channelID, kNow, tag );
            return take( tag )._result;
        }

        ChatCompletion send( AccountID accountID, string_view text, string_view channelID = kWorld, UnixMilliseconds now = kNow )
        {
            const uint64 tag = _nextTag++;
            _service.sendMessage( accountID, channelID, text, now, tag );
            return take( tag );
        }

        ChatCompletion whisper( AccountID accountID, AccountID recipientID, string_view text )
        {
            const uint64 tag = _nextTag++;
            _service.sendWhisper( accountID, recipientID, text, kNow, tag );
            return take( tag );
        }

        ChatCompletion history( AccountID accountID, string_view channelID = kWorld, string_view cursor = "", int32 maxCount = 10 )
        {
            const uint64 tag = _nextTag++;
            _service.readHistory( accountID, channelID, cursor, maxCount, tag );
            return take( tag );
        }

        ChatServiceResult report( AccountID accountID, const ChatMessage& message, string_view reason = "abuse", UnixMilliseconds now = kNow )
        {
            ChatReportRequest request;
            request._channelID = message._channelID;
            request._reason    = string( reason );
            request._sent      = message._sent;
            request._serverID  = message._serverID;
            request._sequence  = message._sequence;
            const uint64 tag   = _nextTag++;
            _service.reportMessage( accountID, request, now, tag );
            return take( tag )._result;
        }

        vector<ChatDelivery> takeDeliveryBatches()
        {
            poll();
            vector<ChatDelivery> listDelivery;
            _service.pollDeliveries( listDelivery );
            return listDelivery;
        }

        vector<ChatTestDelivery> takeDeliveries()
        {
            vector<ChatTestDelivery> listDelivery;
            for ( const ChatDelivery& delivery : takeDeliveryBatches() )
            {
                for ( const AccountID recipientID : delivery._listRecipientID )
                {
                    listDelivery.push_back( ChatTestDelivery{ delivery._message, recipientID } );
                }
            }
            return listDelivery;
        }
    };

    /** @brief 제재 레코드를 씁니다. */
    struct ChatTestUtil
    {
        static constexpr const utf8* kHistoryQueueField = "_listHistoryQueue"; ///< `ChatLogic` 의 `PROPERTY( NoSave )` 칸

        /** @brief 저장소에 쓰려고 쌓아 둔 기록 수입니다. */
        static int32 getQueuedHistoryCount( const ChatLogic& service ) { return static_cast<int32>( test::ReflectedFieldRead::readReference<deque<ChatMessage>>( service, kHistoryQueueField ).size() ); }

        static void muteUntil( MemoryServiceDatabase& database, AccountID accountID, UnixMilliseconds until )
        {
            ServiceSanctionState state;
            SW_EXPECT_TRUE( ServiceSanctionStore::readState( database, accountID, state ) == ServiceStoreResult::Ok );
            state._arrUntilByType[ServiceSanctionType::ChatMute] = until;
            ServiceTransaction transaction;
            ServiceSanctionStore::stageWrite( transaction, accountID, state );
            SW_EXPECT_TRUE( database.commit( transaction ) == ServiceStoreResult::Ok );
        }

        static ChatLogic::Desc makeOpenSettings()
        {
            ChatLogic::Desc settings       = makeChatSettings();
            settings._spam._burstCount     = 1000;
            settings._spam._maxRepeatCount = ChatSpamConfig::kMaxRepeatCount;
            return settings;
        }

        /** @brief 귓속말 참여자 색인 백필을 끝까지 돌립니다(예약 작업이 하는 일). 끝나야 탈퇴 정리가 귓속말 채널을 지운다. */
        static void finishParticipantBackfill( MemoryServiceDatabase& database )
        {
            ServiceBackfillReport report;
            for ( int32 callIndex = 0; callIndex < 16 && report._bDone == false; ++callIndex )
            {
                SW_EXPECT_TRUE( ChatLogicTestAccess::backfillWhisperParticipants( database, Duration::zero(), kNow, report ) == ServiceStoreResult::Ok );
            }
            SW_EXPECT_TRUE( report._bDone );
        }
    };
} // namespace

/** @brief [ChatLogicTest] 시작: 저장소 · 디렉터리가 없거나 건너뛸 글자 파일 · 금칙어 파일을 못 읽으면 서지 않는다 — 거르지 않은 채 열리지 않는다 */
SW_TEST_CASE( ChatLogicTest, InitializeNeedsDependenciesAndFiles )
{
    SW_EXPECT_LOG( "ChatLogic.ChatLogicNeedsServiceStore" );
    SW_EXPECT_LOG( "ChatLogic.ChatLogicNeedsCache" );
    SW_EXPECT_LOG( "ChatLogic.ChatLogicNoSpamLimit" );
    SW_EXPECT_LOG( "ChatLogic.ChatLogicBannedWordFile" );
    SW_EXPECT_LOG( "File.NotFound" );
    MemoryServiceDatabase    database;
    MemoryServiceStore       store( &database );
    ServiceScheduler         scheduler;
    FakeDirectory            directory;
    test::MemoryCacheFixture cache;
    ChatLogic                service;
    SW_EXPECT_FALSE( service.initialize( ChatLogic::Dependencies{}, ChatLogic::Desc{} ) );

    scheduler.initialize( store, 1 );
    ChatLogic::Dependencies dependencies;
    dependencies._pStore            = &store;
    dependencies._pDirectory        = &directory;
    dependencies._pScheduler        = &scheduler;
    ChatLogic::Desc settings        = makeChatSettings();
    settings._ignoredCharactersPath = ProcessRoots::get()._project.join( "Config/Server/Online/ChatIgnoredCharacters.txt" );
    settings._bannedWordsPath       = test::TestRunner::makeScratchPath( "missing_banned.txt" );
    SW_EXPECT_FALSE( service.initialize( dependencies, settings ) ); // 한도를 서버 전체로 셀 캐시가 없다 — 서버마다 세는 갈래로 물러나지 않는다

    dependencies._pRouter = &cache._router;
    SW_EXPECT_FALSE( service.initialize( dependencies, settings ) );

    settings._bannedWordsPath = {};
    settings._spam            = ChatSpamConfig{}; // 도배 한도가 비었다 — 코드 기본값으로 열리지 않는다
    SW_EXPECT_FALSE( service.initialize( dependencies, settings ) );
}

/** @brief [ChatLogicTest] 채널: 규칙 밖 id 는 Invalid, 길드 · 파티는 클라이언트가 못 들어간다. 접속하지 않은 계정은 들어갈 수 없고, 16 개까지이며, 나가면 수가 준다 */
SW_TEST_CASE( ChatLogicTest, JoinAndLeaveRules )
{
    MemoryServiceDatabase database;
    ChatFixture           fixture( database, nullptr, kServerA );

    SW_EXPECT_TRUE( fixture.join( kAlice, "Bad Channel" ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.join( kAlice, "nope.kr" ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.join( kAlice, "guild.1" ).hasError( OnlineError::kInvalidRequest ) ); // 길드 id 칸은 16진 16자다
    SW_EXPECT_TRUE( fixture.join( kAlice, ChatChannelID::makeGuild( 1 ) ) == ChatResult::NotJoinable );
    SW_EXPECT_TRUE( fixture.join( kAlice, ChatChannelID::makeParty( 1 ) ) == ChatResult::NotJoinable );
    SW_EXPECT_TRUE( fixture.join( 99 ) == ChatResult::TargetOffline );

    SW_EXPECT_TRUE( fixture.join( kAlice ) == ChatResult::Ok );
    SW_EXPECT_TRUE( fixture.join( kAlice ) == ChatResult::Ok ); // 두 번 들어와도 한 번이다
    SW_EXPECT_EQUAL( 1, ChatLogicTestAccess::getLocalMemberCount( fixture._service, kWorld ) );

    for ( int32 index = 1; index < kChannelLimit; ++index )
    {
        fixed_string<constant::buffer::kMax32> channelID;
        formatstring( channelID, "custom.room%#", index );
        SW_REQUIRE_TRUE( fixture.join( kAlice, channelID.view() ) == ChatResult::Ok );
    }
    SW_EXPECT_TRUE( fixture.join( kAlice, "custom.over" ) == ChatResult::TooManyChannels );
    SW_EXPECT_TRUE( fixture._service.addMember( kAlice, "whisper.x", kNow ).hasError( OnlineError::kInvalidRequest ) ); // 서버 시스템도 귓속말 채널은 못 넣는다

    fixture._service.leaveChannel( kAlice, ChatChannelID::makeGuild( 1 ), 50 );
    SW_EXPECT_TRUE( fixture.take( 50 )._result == ChatResult::NotJoinable );
    fixture._service.leaveChannel( kAlice, "Bad Channel", 52 );
    SW_EXPECT_TRUE( fixture.take( 52 )._result.hasError( OnlineError::kInvalidRequest ) ); // 들어가기와 같은 답이다
    fixture._service.leaveChannel( kAlice, kWorld, 51 );
    SW_EXPECT_TRUE( fixture.take( 51 )._result == ChatResult::Ok );
    SW_EXPECT_EQUAL( 0, ChatLogicTestAccess::getLocalMemberCount( fixture._service, kWorld ) );
    SW_EXPECT_TRUE( fixture.join( kAlice, "custom.over" ) == ChatResult::Ok );
}

/** @brief [ChatLogicTest] 말하기: 멤버에게 전달하고 되울림과 번호 · 이름 · 시각을 돌려준다. 멤버가 아니면 NotMember, 빈 글 · 긴 글 · 깨진 UTF-8 은 Invalid 다 */
SW_TEST_CASE( ChatLogicTest, SendDeliversToMembers )
{
    MemoryServiceDatabase database;
    ChatFixture           fixture( database, nullptr, kServerA, ChatTestUtil::makeOpenSettings() );
    SW_EXPECT_TRUE( fixture.join( kAlice ) == ChatResult::Ok );
    SW_EXPECT_TRUE( fixture.join( kBob ) == ChatResult::Ok );

    const ChatCompletion sent = fixture.send( kAlice, "hello" );
    SW_EXPECT_TRUE( sent._result == ChatResult::Ok );
    SW_EXPECT_EQUAL( ChatProtocol::Table::getIDOf<ChatSendMethod>(), sent._method );
    SW_EXPECT_EQUAL( string( "hello" ), sent._message._text );
    SW_EXPECT_EQUAL( string( "user11" ), sent._message._senderName );
    SW_EXPECT_EQUAL( kNow.count(), sent._message._sent.count() );
    SW_EXPECT_EQUAL( kServerA, sent._message._serverID );
    SW_EXPECT_TRUE( sent._message._type == ChatChannelType::World );

    const vector<ChatTestDelivery> listDelivery = fixture.takeDeliveries();
    SW_REQUIRE_EQUAL( size_t( 2 ), listDelivery.size() ); // 보낸 사람도 받는다 — 다른 창이 같은 채널을 볼 수 있다
    SW_EXPECT_EQUAL( string( "hello" ), listDelivery[1]._message._text );

    SW_EXPECT_TRUE( fixture.send( kCarol, "x" )._result == ChatResult::NotMember );
    SW_EXPECT_TRUE( fixture.send( 99, "x" )._result == ChatResult::NotMember );
    SW_EXPECT_TRUE( fixture.send( kAlice, "x", "custom.none" )._result == ChatResult::NotMember );
    SW_EXPECT_TRUE( fixture.send( kAlice, "" )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.send( kAlice, string( static_cast<size_t>( ChatLimit::kMaxTextSize ) + 1, 'x' ) )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.send( kAlice, "bad\xFF" )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.takeDeliveries().empty() );
}

/** @brief [ChatLogicTest] 채널 말 하나는 전달 하나다: 메시지를 한 번 담고 멤버를 받는 사람 목록에 넣는다(멤버마다 메시지를 복사하지 않는다) */
SW_TEST_CASE( ChatLogicTest, ChannelSendIsOneDeliveryForAllMembers )
{
    MemoryServiceDatabase database;
    ChatFixture           fixture( database, nullptr, kServerA, ChatTestUtil::makeOpenSettings() );
    SW_EXPECT_TRUE( fixture.join( kAlice ) == ChatResult::Ok );
    SW_EXPECT_TRUE( fixture.join( kBob ) == ChatResult::Ok );
    SW_EXPECT_TRUE( fixture.join( kCarol ) == ChatResult::Ok );

    const string text( 64, 'x' ); // 작은 글 최적화에 들지 않는 길이 — 복사였다면 받는 사람마다 할당이다
    SW_EXPECT_TRUE( fixture.send( kAlice, text )._result == ChatResult::Ok );

    const vector<ChatDelivery> listDelivery = fixture.takeDeliveryBatches();
    SW_REQUIRE_EQUAL( size_t( 1 ), listDelivery.size() );
    SW_EXPECT_EQUAL( text, listDelivery[0]._message._text );
    SW_EXPECT_EQUAL( size_t( 3 ), listDelivery[0]._listRecipientID.size() );
}

/** @brief [ChatLogicTest] 채팅 금지: 첫 말하기는 제재를 읽은 뒤 처리해 Muted 와 남은 시간을 돌려주고, 시한이 지나면 말할 수 있다. GM 이 바꾸면 다음 말하기 전에 다시 읽는다 */
SW_TEST_CASE( ChatLogicTest, MuteBlocksSending )
{
    MemoryServiceDatabase database;
    ChatFixture           fixture( database, nullptr, kServerA, ChatTestUtil::makeOpenSettings() );
    ChatTestUtil::muteUntil( database, kAlice, kNow + Duration::fromMilliseconds( 5000 ) );
    SW_EXPECT_TRUE( fixture._service.addMember( kAlice, kWorld, kNow ) == ChatResult::Ok );

    const ChatCompletion muted = fixture.send( kAlice, "hi" );
    SW_EXPECT_TRUE( muted._result == ChatResult::Muted );
    SW_EXPECT_EQUAL( int64( 5000 ), muted._retryAfter.toMilliseconds() );
    SW_EXPECT_TRUE( fixture.takeDeliveries().empty() );
    SW_EXPECT_TRUE( fixture.send( kAlice, "hi", kWorld, kNow + Duration::fromMilliseconds( 5000 ) )._result == ChatResult::Ok );

    ChatTestUtil::muteUntil( database, kAlice, kNow + Duration::fromMilliseconds( 90000 ) );
    SW_EXPECT_TRUE( fixture.send( kAlice, "again", kWorld, kNow + Duration::fromMilliseconds( 5001 ) )._result == ChatResult::Ok ); // 캐시가 아직 살아 있다
    fixture._service.invalidateSanctionCache( kAlice );
    SW_EXPECT_TRUE( fixture.send( kAlice, "after", kWorld, kNow + Duration::fromMilliseconds( 5002 ) )._result == ChatResult::Muted );
}

/** @brief [ChatLogicTest] 채널 범위 채팅 금지는 그 채널 대화방에만 걸린다 */
SW_TEST_CASE( ChatLogicTest, ScopedMuteAppliesOnlyToItsScope )
{
    MemoryServiceDatabase database;
    ChatFixture           fixture( database, nullptr, kServerA, ChatTestUtil::makeOpenSettings() );
    ServiceSanctionState  state;
    SW_REQUIRE_TRUE( ServiceSanctionStore::setScoped( state, ServiceScopedSanctionType::ChatMute, ChatChannelID::makeChannel( 1 ), kNow + Duration::fromMilliseconds( 5000 ), kNow ) );
    ServiceTransaction transaction;
    ServiceSanctionStore::stageWrite( transaction, kAlice, state );
    SW_REQUIRE_TRUE( database.commit( transaction ) == ServiceStoreResult::Ok );

    const string channel = ChatChannelID::makeChannel( 1 );
    SW_EXPECT_TRUE( fixture._service.addMember( kAlice, channel, kNow ) == ChatResult::Ok );
    SW_EXPECT_TRUE( fixture._service.addMember( kAlice, kWorld, kNow ) == ChatResult::Ok );
    SW_EXPECT_TRUE( fixture.send( kAlice, "hi", channel )._result == ChatResult::Muted );
    SW_EXPECT_TRUE( fixture.send( kAlice, "hi" )._result == ChatResult::Ok );
}

/** @brief [ChatLogicTest] 제재를 읽는 도중 GM 이 바꾸면 그 읽기(이전 값)를 믿지 않고 다시 읽는다 — 금지 직후 말이 새지 않는다 */
SW_TEST_CASE( ChatLogicTest, RefreshDuringSanctionReadReadsAgain )
{
    MemoryServiceDatabase database;
    ChatFixture           fixture( database, nullptr, kServerA, ChatTestUtil::makeOpenSettings() );
    SW_EXPECT_TRUE( fixture._service.addMember( kAlice, kWorld, kNow ) == ChatResult::Ok ); // 읽기를 맡겼다. 메모리 저장소는 이미 읽었고 완료만 남았다
    fixture._service.sendMessage( kAlice, kWorld, "leak", kNow, 7 );

    ChatTestUtil::muteUntil( database, kAlice, kNow + Duration::fromMilliseconds( 5000 ) );
    fixture._service.invalidateSanctionCache( kAlice );
    SW_EXPECT_TRUE( fixture.take( 7 )._result == ChatResult::Muted );
    SW_EXPECT_TRUE( fixture.takeDeliveries().empty() );
}

/** @brief [ChatLogicTest] 제재를 읽는 동안의 말하기는 상한까지 기다리고, 넘으면 RateLimited 다. 읽기가 실패하면 기다리던 말은 Unavailable 이고, 떠나도 끝을 알린다 */
SW_TEST_CASE( ChatLogicTest, PendingSendsAreBoundedAndFinished )
{
    MemoryServiceDatabase database;
    ChatLogic::Desc       settings    = ChatTestUtil::makeOpenSettings();
    settings._maxPendingSendPerMember = 2;
    ChatFixture fixture( database, nullptr, kServerA, settings );
    SW_EXPECT_TRUE( fixture._service.addMember( kAlice, kWorld, kNow ) == ChatResult::Ok );
    fixture._service.sendMessage( kAlice, kWorld, "a", kNow, 1 );
    fixture._service.sendMessage( kAlice, kWorld, "b", kNow, 2 );
    fixture._service.sendMessage( kAlice, kWorld, "c", kNow, 3 );
    vector<ChatCompletion> listCompletion;
    fixture._service.takeCompletions( listCompletion );
    SW_REQUIRE_EQUAL( size_t( 1 ), listCompletion.size() );
    SW_EXPECT_EQUAL( uint64( 3 ), listCompletion[0]._requestTag );
    SW_EXPECT_TRUE( listCompletion[0]._result == ChatResult::RateLimited );
    SW_EXPECT_EQUAL( settings._pendingSendRetryAfter.toMilliseconds(), listCompletion[0]._retryAfter.toMilliseconds() );
    fixture.poll();
    listCompletion.clear();
    fixture._service.takeCompletions( listCompletion );
    SW_EXPECT_EQUAL( size_t( 2 ), listCompletion.size() );

    MemoryServiceDatabaseTestAccess::armFault( database, ServiceStoreFault::RejectRead );
    SW_EXPECT_TRUE( fixture._service.addMember( kBob, kWorld, kNow ) == ChatResult::Ok ); // 읽기가 진다
    fixture._service.sendMessage( kBob, kWorld, "x", kNow, 4 );
    SW_EXPECT_TRUE( fixture.take( 4 )._result.hasError( OnlineError::kUnavailable ) ); // 막을 수 있는지 모르면 내보내지 않는다

    SW_EXPECT_TRUE( fixture._service.addMember( kCarol, kWorld, kNow ) == ChatResult::Ok );
    fixture._service.sendMessage( kCarol, kWorld, "y", kNow, 5 );
    fixture._service.removeAccount( kCarol );
    SW_EXPECT_TRUE( fixture.take( 5 )._result.hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_EQUAL( 2, ChatLogicTestAccess::getLocalMemberCount( fixture._service, kWorld ) );
}

/** @brief [ChatLogicTest] 도배 · 반복은 기다릴 시간과 함께 거절하고, 금칙어는 가려서 나간다. 거절 방식이면 Rejected 다 */
SW_TEST_CASE( ChatLogicTest, SpamAndFilterApplyToSends )
{
    const AbsolutePath bannedPath = test::TestRunner::makeScratchPath( "banned.txt" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( bannedPath, "badword\n" ).has_value() );

    MemoryServiceDatabase database;
    ChatLogic::Desc       settings = makeChatSettings();
    settings._spam._burstCount     = 6; // 서버 전체 창은 3 개 · 3 초다
    settings._spam._refillInterval = Duration::fromMilliseconds( 1000 );
    settings._spam._maxRepeatCount = 1;
    settings._bannedWordsPath      = bannedPath;
    ChatFixture fixture( database, nullptr, kServerA, settings );
    SW_EXPECT_TRUE( fixture.join( kAlice ) == ChatResult::Ok );

    const ChatCompletion masked = fixture.send( kAlice, "a badword b" );
    SW_EXPECT_TRUE( masked._result == ChatResult::Ok );
    SW_EXPECT_EQUAL( string( "a ******* b" ), masked._message._text );

    SW_EXPECT_TRUE( fixture.send( kAlice, "one" )._result == ChatResult::Ok );
    SW_EXPECT_TRUE( fixture.send( kAlice, "one" )._result == ChatResult::Repeated );
    SW_EXPECT_TRUE( fixture.send( kAlice, "two" )._result == ChatResult::Ok ); // 반복 거절은 몫을 쓰지 않는다
    const ChatCompletion limited = fixture.send( kAlice, "three" );
    SW_EXPECT_TRUE( limited._result == ChatResult::RateLimited );
    SW_EXPECT_TRUE( limited._retryAfter > Duration::zero() );

    MemoryServiceDatabase rejectDatabase;
    settings._filterMode = ChatFilterMode::Reject;
    ChatFixture rejecting( rejectDatabase, nullptr, kServerA, settings );
    SW_EXPECT_TRUE( rejecting.join( kAlice ) == ChatResult::Ok );
    SW_EXPECT_TRUE( rejecting.send( kAlice, "a badword b" )._result == ChatResult::Rejected );
    SW_EXPECT_TRUE( rejecting.takeDeliveries().empty() );
}

/** @brief [ChatLogicTest] 캐시가 말하기 · 신고를 세지 못하면 내보내지 않고 Unavailable 이다(fail-closed) */
SW_TEST_CASE( ChatLogicTest, SendsAndReportsAreRefusedWhenTheCacheCannotCount )
{
    MemoryServiceDatabase database;
    ChatFixture           fixture( database, nullptr, kServerA, ChatTestUtil::makeOpenSettings() );
    SW_EXPECT_TRUE( fixture.join( kAlice ) == ChatResult::Ok );
    SW_EXPECT_TRUE( fixture.join( kBob ) == ChatResult::Ok );
    const ChatMessage target = fixture.send( kAlice, "abusive" )._message;
    fixture.flush();
    (void)fixture.takeDeliveries();

    fixture._cache._store.shutdown(); // 이 뒤의 셈은 모두 Unavailable 로 돌아온다
    SW_EXPECT_TRUE( fixture.send( kAlice, "after" )._result.hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_TRUE( fixture.takeDeliveries().empty() );
    SW_EXPECT_TRUE( fixture.report( kBob, target ).hasError( OnlineError::kUnavailable ) );
}

/** @brief [ChatLogicTest] 차단: 막은 사람의 채널 말은 받는 쪽에게 안 가고, 귓속말은 보낸 사람에게 Ok 로 보이면서 버려진다 — 막았는지 드러내지 않는다 */
SW_TEST_CASE( ChatLogicTest, BlockedSenderIsSilentlyDropped )
{
    MemoryServiceDatabase database;
    ChatFixture           fixture( database, nullptr, kServerA, ChatTestUtil::makeOpenSettings() );
    fixture._policy._listBlocked.push_back( make_pair( kBob, kAlice ) );
    SW_EXPECT_TRUE( fixture.join( kAlice ) == ChatResult::Ok );
    SW_EXPECT_TRUE( fixture.join( kBob ) == ChatResult::Ok );

    SW_EXPECT_TRUE( fixture.send( kAlice, "hi" )._result == ChatResult::Ok );
    const vector<ChatTestDelivery> listChannel = fixture.takeDeliveries();
    SW_REQUIRE_EQUAL( size_t( 1 ), listChannel.size() );
    SW_EXPECT_EQUAL( kAlice, listChannel[0]._recipientID );

    const ChatCompletion whispered = fixture.whisper( kAlice, kBob, "psst" );
    SW_EXPECT_TRUE( whispered._result == ChatResult::Ok );
    SW_EXPECT_TRUE( fixture.takeDeliveries().empty() );
}

/** @brief [ChatLogicTest] 내가 막은 상대에게 하는 귓속말은 TargetOffline 이고 전하지도 기록하지도 않는다. 내 관계를 아직 읽지 않았으면 kUnavailable 이고, 읽은 뒤에는 간다 */
SW_TEST_CASE( ChatLogicTest, WhisperToAnAccountIBlockedIsRefused )
{
    MemoryServiceDatabase database;
    ChatFixture           fixture( database, nullptr, kServerA, ChatTestUtil::makeOpenSettings() );
    fixture._policy._listBlocked.push_back( make_pair( kAlice, kBob ) );
    SW_EXPECT_TRUE( fixture.whisper( kAlice, kBob, "psst" )._result == ChatResult::TargetOffline );
    fixture._policy._listBlocked.clear();
    fixture._policy._listUnknownOwner.push_back( kAlice );
    SW_EXPECT_TRUE( fixture.whisper( kAlice, kBob, "early" )._result.hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_TRUE( fixture.takeDeliveries().empty() );
    fixture.flush();
    SW_EXPECT_EQUAL( 0, database.countRecords( ChatLogic::getHistoryTable().getName() ) );

    fixture._policy._listUnknownOwner.clear();
    SW_EXPECT_TRUE( fixture.whisper( kAlice, kBob, "hello" )._result == ChatResult::Ok );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.takeDeliveries().size() );
}

/** @brief [ChatLogicTest] 귓속말 기록은 새 글이 없어도 보존 기간이 지나면 지워진다(감사 O-9 — 쌍 채널은 다시 쓰이지 않는다) */
SW_TEST_CASE( ChatLogicTest, WhisperHistoryExpiresWithoutNewMessages )
{
    MemoryServiceDatabase database;
    ChatFixture           fixture( database, nullptr, kServerA, ChatTestUtil::makeOpenSettings() );
    SW_EXPECT_TRUE( fixture.whisper( kAlice, kBob, "psst" )._result == ChatResult::Ok );
    fixture.flush();
    const hashed_string& historyTable = ChatLogic::getHistoryTable().getName();
    SW_REQUIRE_EQUAL( 1, database.countRecords( historyTable ) );

    ServiceTTLRule              rule = ChatLogic::makeTTLRule( 30 * kChatDay );
    ServiceTTLRule::SweepReport report;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( database, rule, kNow + 29 * kChatDay, 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, database.countRecords( historyTable ) ); // 아직 기간 안이다
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( database, rule, kNow + 31 * kChatDay, 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, database.countRecords( historyTable ) );
    SW_EXPECT_EQUAL( 0, database.countRecords( ChatLogic::getHistoryIndexTable() ) );
}

/** @brief [ChatLogicTest] 색인 없이 쓴 옛 귓속말 기록도 31 일 뒤 쓸기에서 지워진다 — 운영 규칙의 백필이 채널 · 날짜 줄을 채운다(감사 O-9) */
SW_TEST_CASE( ChatLogicTest, LegacyWhisperHistoryIsBackfilledAndExpires )
{
    MemoryServiceDatabase database;
    ChatFixture           fixture( database, nullptr, kServerA, ChatTestUtil::makeOpenSettings() );
    SW_EXPECT_TRUE( fixture.whisper( kAlice, kBob, "psst" )._result == ChatResult::Ok );
    fixture.flush();
    const hashed_string&  historyTable = ChatLogic::getHistoryTable().getName();
    const hashed_string&  expiryTable  = ChatLogic::getHistoryIndexTable().getName();
    vector<ServiceRecord> listIndex; // 색인보다 먼저 쓴 기록으로 만든다
    SW_REQUIRE_TRUE( ServiceStoreTestAccess::listRecords( database, expiryTable, { "", "", 100 }, listIndex ) == ServiceStoreResult::Ok );
    ServiceTransaction dropIndex;
    for ( const ServiceRecord& entry : listIndex )
    {
        dropIndex.erase( expiryTable, entry._key );
    }
    SW_REQUIRE_TRUE( database.commit( dropIndex ) == ServiceStoreResult::Ok );
    SW_REQUIRE_EQUAL( 0, database.countRecords( expiryTable ) );
    SW_REQUIRE_EQUAL( 1, database.countRecords( historyTable ) );

    ServiceTTLRule              rule = ChatLogic::makeTTLRule( 30 * kChatDay );
    ServiceTTLRule::SweepReport report;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( database, rule, kNow + 29 * kChatDay, 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, report._backfilledCount );
    SW_EXPECT_EQUAL( 1, database.countRecords( historyTable ) ); // 아직 기간 안이다
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( database, rule, kNow + 31 * kChatDay, 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, database.countRecords( historyTable ) );
    SW_EXPECT_EQUAL( 0, database.countRecords( expiryTable ) );
}

/** @brief [ChatLogicTest] 귓속말: 자신 · 0 은 Invalid, 상대가 이 서버에 있으면 그 사람에게만 가고 당사자가 기록을 읽는다. 서버가 하나인데 상대가 없으면 TargetOffline 이다 */
SW_TEST_CASE( ChatLogicTest, WhisperOnOneServer )
{
    MemoryServiceDatabase database;
    ChatFixture           fixture( database, nullptr, kServerA, ChatTestUtil::makeOpenSettings() );
    SW_EXPECT_TRUE( fixture.whisper( kAlice, kAlice, "x" )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.whisper( kAlice, kInvalidAccountID, "x" )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.whisper( kAlice, 99, "x" )._result == ChatResult::TargetOffline );

    const ChatCompletion whispered = fixture.whisper( kAlice, kBob, "psst" );
    SW_EXPECT_TRUE( whispered._result == ChatResult::Ok );
    SW_EXPECT_EQUAL( ChatProtocol::Table::getIDOf<ChatWhisperMethod>(), whispered._method );
    SW_EXPECT_TRUE( whispered._message._type == ChatChannelType::Whisper );
    const vector<ChatTestDelivery> listDelivery = fixture.takeDeliveries();
    SW_REQUIRE_EQUAL( size_t( 1 ), listDelivery.size() );
    SW_EXPECT_EQUAL( kBob, listDelivery[0]._recipientID );

    fixture.flush();
    const string channelID = ChatChannelID::makeWhisper( kAlice, kBob );
    SW_EXPECT_EQUAL( channelID, ChatChannelID::makeWhisper( kBob, kAlice ) );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.history( kBob, channelID )._listHistory.size() );
    SW_EXPECT_TRUE( fixture.history( kCarol, channelID )._result == ChatResult::NotMember ); // 제삼자는 읽지 못한다
}

/** @brief [ChatLogicTest] 서버 둘: 채널 말은 버스로 그 채널 멤버가 있는 서버에 간다. 낸 서버는 다시 받지 않고, 멤버가 모두 나가면 구독을 푼다 */
SW_TEST_CASE( ChatLogicTest, ChannelMessagesCrossServers )
{
    MemoryServiceDatabase database;
    LocalServerBusBroker  broker;
    ChatFixture           rigA( database, &broker, kServerA, ChatTestUtil::makeOpenSettings() );
    ChatFixture           rigB( database, &broker, kServerB, ChatTestUtil::makeOpenSettings() );
    SW_EXPECT_TRUE( rigA.join( kAlice ) == ChatResult::Ok );
    SW_EXPECT_TRUE( rigB.join( kBob ) == ChatResult::Ok );
    rigA.poll();
    rigB.poll();

    SW_EXPECT_TRUE( rigA.send( kAlice, "hello" )._result == ChatResult::Ok );
    rigA.poll();
    const vector<ChatTestDelivery> listA = rigA.takeDeliveries();
    const vector<ChatTestDelivery> listB = rigB.takeDeliveries();
    SW_REQUIRE_EQUAL( size_t( 1 ), listA.size() ); // 자기 서버의 것을 두 번 받지 않는다
    SW_REQUIRE_EQUAL( size_t( 1 ), listB.size() );
    SW_EXPECT_EQUAL( kBob, listB[0]._recipientID );
    SW_EXPECT_EQUAL( string( "hello" ), listB[0]._message._text );

    rigB._service.removeAccount( kBob );
    rigB.poll();
    SW_EXPECT_TRUE( rigA.send( kAlice, "again" )._result == ChatResult::Ok );
    rigA.poll();
    SW_EXPECT_TRUE( rigB.takeDeliveries().empty() );
}

/** @brief [ChatLogicTest] 서버 둘의 귓속말: 접속 상태로 서버를 찾아 그 서버로 보낸다. 없거나 그사이 이 서버를 떠났으면 TargetOffline, 찾기 실패는 kUnavailable 이고, 받는 서버의 차단은 보낸 쪽에 드러나지 않는다 */
SW_TEST_CASE( ChatLogicTest, WhisperCrossesServers )
{
    MemoryServiceDatabase database;
    LocalServerBusBroker  broker;
    ChatFixture           rigA( database, &broker, kServerA, ChatTestUtil::makeOpenSettings() );
    ChatFixture           rigB( database, &broker, kServerB, ChatTestUtil::makeOpenSettings() );
    rigA._directory._listOnline = vector<AccountID>{ kAlice };
    rigB._directory._listOnline = vector<AccountID>{ kBob };
    rigA.poll();
    rigB.poll();

    rigA._service.sendWhisper( kAlice, kBob, "psst", kNow, 1 );
    rigA.poll();
    SW_REQUIRE_EQUAL( size_t( 1 ), rigA._presence._listFind.size() );
    SW_EXPECT_EQUAL( 1, rigA._service.getPendingCount() );
    rigA._presence.answer( kServerB );
    SW_EXPECT_TRUE( rigA.take( 1 )._result == ChatResult::Ok );
    const vector<ChatTestDelivery> listB = rigB.takeDeliveries();
    SW_REQUIRE_EQUAL( size_t( 1 ), listB.size() );
    SW_EXPECT_EQUAL( kBob, listB[0]._recipientID );

    rigA._service.sendWhisper( kAlice, kBob, "gone", kNow, 2 );
    rigA.poll();
    rigA._presence.answer( 0 );
    SW_EXPECT_TRUE( rigA.take( 2 )._result == ChatResult::TargetOffline );
    rigA._service.sendWhisper( kAlice, kBob, "self", kNow, 3 );
    rigA.poll();
    rigA._presence.answer( kServerA );
    SW_EXPECT_TRUE( rigA.take( 3 )._result == ChatResult::TargetOffline );
    rigA._service.sendWhisper( kAlice, kBob, "cache down", kNow, 5 );
    rigA.poll();
    rigA._presence.fail(); // 찾기 실패는 TargetOffline 이 아니다 — 받는 사람이 있는지 모른다
    SW_EXPECT_TRUE( rigA.take( 5 )._result.hasError( OnlineError::kUnavailable ) );

    rigB._policy._listBlocked.push_back( make_pair( kBob, kAlice ) );
    rigA._service.sendWhisper( kAlice, kBob, "blocked", kNow, 4 );
    rigA.poll();
    rigA._presence.answer( kServerB );
    SW_EXPECT_TRUE( rigA.take( 4 )._result == ChatResult::Ok );
    SW_EXPECT_TRUE( rigB.takeDeliveries().empty() );
}

/** @brief [ChatLogicTest] 다른 서버에서 GM 이 금지하면 버스 알림으로 제재 캐시를 버린다 */
SW_TEST_CASE( ChatLogicTest, SanctionChangeOverBusRefreshes )
{
    MemoryServiceDatabase database;
    LocalServerBusBroker  broker;
    ChatFixture           fixture( database, &broker, kServerA, ChatTestUtil::makeOpenSettings() );
    SW_EXPECT_TRUE( fixture.join( kAlice ) == ChatResult::Ok );
    SW_EXPECT_TRUE( fixture.send( kAlice, "before" )._result == ChatResult::Ok );

    ChatTestUtil::muteUntil( database, kAlice, kNow + Duration::fromMilliseconds( 5000 ) );
    LocalServerBus         gmTransport( &broker, kServerB );
    ServerBus              gmBus( gmTransport, fixture._busReadLog );
    ServiceSanctionChanged changed;
    changed._accountID = kAlice;
    SW_REQUIRE_TRUE( ServiceSanctionStore::kChangedTopic.publish( gmBus, changed ) );
    fixture.poll();
    SW_EXPECT_TRUE( fixture.send( kAlice, "after" )._result == ChatResult::Muted );
}

/** @brief [ChatLogicTest] 기록: update 가 쓰고, 최근 것부터 읽으며, 커서로 이어 읽고 끝이면 커서가 빈다. 들어가지 않은 채널 · 틀린 요청은 거절한다 */
SW_TEST_CASE( ChatLogicTest, HistoryPagesNewestFirst )
{
    MemoryServiceDatabase database;
    ChatFixture           fixture( database, nullptr, kServerA, ChatTestUtil::makeOpenSettings() );
    SW_EXPECT_TRUE( fixture.join( kAlice ) == ChatResult::Ok );
    for ( int32 index = 0; index < 5; ++index )
    {
        fixed_string<constant::buffer::kMax32> text;
        formatstring( text, "m%#", index );
        SW_REQUIRE_TRUE( fixture.send( kAlice, text.view(), kWorld, kNow + Duration::fromMilliseconds( index ) )._result == ChatResult::Ok );
    }
    SW_EXPECT_EQUAL( 5, ChatTestUtil::getQueuedHistoryCount( fixture._service ) );
    SW_EXPECT_TRUE( fixture.history( kAlice )._listHistory.empty() ); // 아직 쓰지 않았다

    fixture.flush();
    SW_EXPECT_EQUAL( 0, ChatTestUtil::getQueuedHistoryCount( fixture._service ) );
    const ChatCompletion first = fixture.history( kAlice, kWorld, "", 3 );
    SW_REQUIRE_EQUAL( size_t( 3 ), first._listHistory.size() );
    SW_EXPECT_EQUAL( string( "m4" ), first._listHistory[0]._text );
    SW_EXPECT_EQUAL( string( "m2" ), first._listHistory[2]._text );
    SW_EXPECT_FALSE( first._nextCursor.empty() );

    const ChatCompletion second = fixture.history( kAlice, kWorld, first._nextCursor, 3 );
    SW_REQUIRE_EQUAL( size_t( 2 ), second._listHistory.size() );
    SW_EXPECT_EQUAL( string( "m1" ), second._listHistory[0]._text );
    SW_EXPECT_TRUE( second._nextCursor.empty() );

    SW_EXPECT_TRUE( fixture.history( kBob )._result == ChatResult::NotMember );
    SW_EXPECT_TRUE( fixture.history( kAlice, kWorld, "", 0 )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.history( kAlice, kWorld, "", ChatLimit::kMaxHistoryPage + 1 )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.history( kAlice, "Bad Channel" )._result.hasError( OnlineError::kInvalidRequest ) );
}

/** @brief [ChatLogicTest] 기록 정리: TTL 규칙이 기간이 지난 날짜의 기록만 지운다. 저장소가 실패하면 경고하고 버린다. 큐가 차면 오래된 것부터 버린다 */
SW_TEST_CASE( ChatLogicTest, HistoryTrimsAndDropsWhenItMust )
{
    SW_EXPECT_LOG( "ChatLogic.ChatLogicChatHistoryRecords" );
    SW_EXPECT_LOG( "ChatLogic.ChatLogicChatHistoryQueue" );
    MemoryServiceDatabase database;
    ChatLogic::Desc       settings = ChatTestUtil::makeOpenSettings();
    settings._maxQueuedHistory     = 2;
    ChatFixture fixture( database, nullptr, kServerA, settings );
    SW_EXPECT_TRUE( fixture.join( kAlice ) == ChatResult::Ok );

    SW_EXPECT_TRUE( fixture.send( kAlice, "old" )._result == ChatResult::Ok );
    fixture.flush();
    const UnixMilliseconds later = kNow + 2 * kChatDay; // 다른 날짜다 - 색인 줄이 따로 있다
    SW_EXPECT_TRUE( fixture.send( kAlice, "new", kWorld, later )._result == ChatResult::Ok );
    fixture.flush( later );
    SW_EXPECT_EQUAL( 2, database.countRecords( ChatLogic::getHistoryIndexTable() ) );
    ServiceTTLRule              rule = ChatLogic::makeTTLRule( sw::Duration::fromSeconds( 1 ) );
    ServiceTTLRule::SweepReport report;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( database, rule, UnixMilliseconds{ ( kNow.count() / kChatDay.toMilliseconds() + 1 ) * kChatDay.toMilliseconds() + 1000 }, 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, report._deletedCount );
    SW_EXPECT_EQUAL( 1, database.countRecords( ChatLogic::getHistoryIndexTable() ) );
    const ChatCompletion trimmed = fixture.history( kAlice );
    SW_REQUIRE_EQUAL( size_t( 1 ), trimmed._listHistory.size() );
    SW_EXPECT_EQUAL( string( "new" ), trimmed._listHistory[0]._text );

    MemoryServiceDatabaseTestAccess::armFault( database, ServiceStoreFault::RejectCommit );
    SW_EXPECT_TRUE( fixture.send( kAlice, "lost", kWorld, later )._result == ChatResult::Ok );
    fixture.flush( later );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.history( kAlice )._listHistory.size() );

    for ( int32 index = 0; index < 3; ++index )
    {
        fixed_string<constant::buffer::kMax32> text;
        formatstring( text, "q%#", index );
        SW_EXPECT_TRUE( fixture.send( kAlice, text.view(), kWorld, later + Duration::fromMilliseconds( index ) )._result == ChatResult::Ok );
    }
    SW_EXPECT_EQUAL( 2, ChatTestUtil::getQueuedHistoryCount( fixture._service ) );
    fixture.flush( later ); // 버린 수는 말마다가 아니라 다음 틱에 한 줄로 알린다
}

/** @brief [ChatLogicTest] 한 틱이 기록 묶음 여럿을 함께 맡긴다 — 한 묶음(기록 31 개쯤)씩이면 말이 몰릴 때 대기열이 넘쳐 기록을 버린다. 나눠 써도 순서와 색인 줄은 같다 */
SW_TEST_CASE( ChatLogicTest, HistoryBacklogIsWrittenInSeveralBatches )
{
    constexpr int32       kMessageCount = 100;
    MemoryServiceDatabase database;
    ChatFixture           fixture( database, nullptr, kServerA, ChatTestUtil::makeOpenSettings() );
    SW_EXPECT_TRUE( fixture.join( kAlice ) == ChatResult::Ok );
    for ( int32 index = 0; index < kMessageCount; ++index )
    {
        fixed_string<constant::buffer::kMax32> text;
        formatstring( text, "m%#", index );
        SW_REQUIRE_TRUE( fixture.send( kAlice, text.view(), kWorld, kNow + Duration::fromMilliseconds( index ) )._result == ChatResult::Ok );
    }
    fixture.flush();
    SW_EXPECT_EQUAL( 0, ChatTestUtil::getQueuedHistoryCount( fixture._service ) );
    SW_EXPECT_EQUAL( kMessageCount, database.countRecords( ChatLogic::getHistoryTable() ) );
    SW_EXPECT_EQUAL( 1, database.countRecords( ChatLogic::getHistoryIndexTable() ) ); // 묶음마다 넣어도 같은 줄이다
    SW_EXPECT_EQUAL( string( "m99" ), fixture.history( kAlice, kWorld, "", 1 )._listHistory[0]._text );
}

/** @brief [ChatLogicTest] 신고: 기록에 있는 메시지와 앞 메시지를 레코드로 남긴다. 아직 쓰지 않았으면 NotFound, 자기 메시지 · 틀린 사유는 Invalid, 들어가지 않은 채널은 NotMember, 많이 내면 RateLimited 다 */
SW_TEST_CASE( ChatLogicTest, ReportCapturesContext )
{
    MemoryServiceDatabase database;
    ChatLogic::Desc       settings = ChatTestUtil::makeOpenSettings();
    settings._reportBurst          = 4; // 서버 전체 창은 2 개다
    ChatFixture fixture( database, nullptr, kServerA, settings );
    SW_EXPECT_TRUE( fixture.join( kAlice ) == ChatResult::Ok );
    SW_EXPECT_TRUE( fixture.join( kBob ) == ChatResult::Ok );

    const ChatMessage before = fixture.send( kAlice, "context", kWorld, kNow )._message;
    const ChatMessage target = fixture.send( kAlice, "abusive", kWorld, kNow + Duration::fromMilliseconds( 1 ) )._message;
    const ChatMessage mine   = fixture.send( kBob, "mine", kWorld, kNow + Duration::fromMilliseconds( 2 ) )._message;
    SW_EXPECT_TRUE( fixture.report( kBob, target ).hasError( OnlineError::kNotFound ) ); // 아직 쓰지 않았다 — 도배 몫을 하나 쓴다

    fixture.flush();
    SW_EXPECT_TRUE( fixture.report( kCarol, target ) == ChatResult::NotMember );
    SW_EXPECT_TRUE( fixture.report( kBob, target, "Bad Reason!" ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.report( kBob, target ) == ChatResult::Ok );
    SW_EXPECT_TRUE( fixture.report( kBob, target ) == ChatResult::RateLimited );
    fixture._cache._clock.advance( settings.getReportLimit()._window ); // 서버 전체 창은 캐시의 TTL 이 지나야 닫힌다
    SW_EXPECT_TRUE( fixture.report( kBob, mine, "abuse", kNow + settings.getReportLimit()._window ).hasError( OnlineError::kInvalidRequest ) );

    vector<ServiceReport> listReport;
    string                nextCursor;
    SW_REQUIRE_TRUE( ServiceReportStore::listReports( database, true, "", 10, listReport, nextCursor ) == ServiceStoreResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), listReport.size() );
    const ServiceReport& report = listReport[0];
    SW_EXPECT_EQUAL( kAlice, report._targetID );
    SW_EXPECT_EQUAL( kBob, report._reporterID );
    SW_EXPECT_EQUAL( string( kWorld ), report._context );
    SW_EXPECT_EQUAL( string( "abuse" ), report._reason );
    SW_REQUIRE_EQUAL( size_t( 2 ), report._listLine.size() );
    SW_EXPECT_EQUAL( before._text, report._listLine[0]._text );
    SW_EXPECT_EQUAL( target._text, report._listLine[1]._text ); // 마지막 줄이 신고 대상이다
}

/** @brief [ChatLogicTest] 같은 신고자가 같은 메시지를 다시 신고하면(사유가 달라도, 응답을 잃은 재시도도) Ok 로 답하고 열린 신고는 하나다. 다른 메시지 신고는 따로 쌓인다 */
SW_TEST_CASE( ChatLogicTest, RepeatedReportOfAMessageIsStoredOnce )
{
    MemoryServiceDatabase database;
    ChatLogic::Desc       settings = ChatTestUtil::makeOpenSettings();
    settings._reportBurst          = 10; // 서버 전체 창은 5 개다 — 아래 세 번은 모두 창 안이라 RateLimited 로 통과하지 않는다
    ChatFixture fixture( database, nullptr, kServerA, settings );
    SW_EXPECT_TRUE( fixture.join( kAlice ) == ChatResult::Ok );
    SW_EXPECT_TRUE( fixture.join( kBob ) == ChatResult::Ok );
    const ChatMessage first  = fixture.send( kAlice, "abusive", kWorld, kNow )._message;
    const ChatMessage second = fixture.send( kAlice, "again", kWorld, kNow + Duration::fromMilliseconds( 1 ) )._message;
    fixture.flush();

    SW_EXPECT_TRUE( fixture.report( kBob, first ) == ChatResult::Ok );
    SW_EXPECT_TRUE( fixture.report( kBob, first, "spam" ) == ChatResult::Ok );
    vector<ServiceReport> listReport;
    string                nextCursor;
    SW_REQUIRE_TRUE( ServiceReportStore::listReports( database, true, "", 10, listReport, nextCursor ) == ServiceStoreResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), listReport.size() );
    SW_EXPECT_EQUAL( string( "abuse" ), listReport[0]._reason ); // 처음 신고가 남는다

    SW_EXPECT_TRUE( fixture.report( kBob, second ) == ChatResult::Ok );
    listReport.clear();
    SW_REQUIRE_TRUE( ServiceReportStore::listReports( database, true, "", 10, listReport, nextCursor ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( size_t( 2 ), listReport.size() );

    // 신고자가 탈퇴하면 계정 id 가 든 멱등 기록은 지우고 신고(GM 증거)는 남긴다
    SW_REQUIRE_EQUAL( 2, database.countRecords( ServiceIdempotencyTestAccess::getTable().getName() ) );
    ChatTestUtil::finishParticipantBackfill( database );
    SW_REQUIRE_TRUE( ChatLogicTestAccess::deleteAccount( database, kBob, kNow ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, database.countRecords( ServiceIdempotencyTestAccess::getTable().getName() ) );
    SW_EXPECT_EQUAL( 0, database.countRecords( ServiceIdempotencyTestAccess::getExpiryTable().getName() ) ); // 색인 줄의 키에도 계정 id 가 든다
    listReport.clear();
    SW_REQUIRE_TRUE( ServiceReportStore::listReports( database, true, "", 10, listReport, nextCursor ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( size_t( 2 ), listReport.size() );
}

/** @brief [ChatLogicTest] 차단한 사람의 글은 기록(History)으로도 읽히지 않는다 — 실시간 전달만 막고 기록으로 다시 보이던 구멍(감사 O-18). 차단하지 않은 사람은 그대로 본다 */
SW_TEST_CASE( ChatLogicTest, HistoryHidesBlockedSenders )
{
    MemoryServiceDatabase database;
    ChatFixture           fixture( database, nullptr, kServerA, ChatTestUtil::makeOpenSettings() );
    SW_EXPECT_TRUE( fixture.join( kAlice ) == ChatResult::Ok );
    SW_EXPECT_TRUE( fixture.join( kBob ) == ChatResult::Ok );
    SW_REQUIRE_TRUE( fixture.send( kAlice, "from alice", kWorld, kNow )._result == ChatResult::Ok );
    SW_REQUIRE_TRUE( fixture.send( kBob, "from bob", kWorld, kNow + Duration::fromMilliseconds( 1 ) )._result == ChatResult::Ok );
    fixture.flush();
    fixture._policy._listBlocked.push_back( make_pair( kBob, kAlice ) ); // 밥이 앨리스를 차단했다

    const ChatCompletion bobView = fixture.history( kBob );
    SW_REQUIRE_EQUAL( size_t( 1 ), bobView._listHistory.size() );
    SW_EXPECT_EQUAL( string( "from bob" ), bobView._listHistory[0]._text );
    SW_EXPECT_EQUAL( size_t( 2 ), fixture.history( kAlice )._listHistory.size() );
}

/**
 * @brief [ChatLogicTest] 읽는 사람의 관계를 아직 모르면(로그인 직후) 기록 읽기는 걸러 낸 쪽 대신 다시 물으라는 Unavailable 이다. 관계를 읽은 뒤에는 막지 않은 사람의 글이 다 보인다
 * @details 변이: "모름" 을 막힌 것으로 접으면 그 쪽이 빈 채로 커서가 넘어가 막지 않은 사람의 글도 영영 못 본다.
 */
SW_TEST_CASE( ChatLogicTest, HistoryWaitsForUnknownRelations )
{
    MemoryServiceDatabase database;
    ChatFixture           fixture( database, nullptr, kServerA, ChatTestUtil::makeOpenSettings() );
    SW_EXPECT_TRUE( fixture.join( kAlice ) == ChatResult::Ok );
    SW_EXPECT_TRUE( fixture.join( kBob ) == ChatResult::Ok );
    SW_REQUIRE_TRUE( fixture.send( kAlice, "from alice", kWorld, kNow )._result == ChatResult::Ok );
    fixture.flush();
    fixture._policy._listUnknownOwner.push_back( kBob );

    const ChatCompletion waiting = fixture.history( kBob );
    SW_EXPECT_TRUE( waiting._result.hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_TRUE( waiting._listHistory.empty() );

    fixture._policy._listUnknownOwner.clear(); // 관계를 읽었다
    const ChatCompletion known = fixture.history( kBob );
    SW_REQUIRE_EQUAL( size_t( 1 ), known._listHistory.size() );
    SW_EXPECT_EQUAL( string( "from alice" ), known._listHistory[0]._text );
}

/** @brief [ChatLogicTest] 길드 추방처럼 그룹 채널에서 뺀 계정은 다른 서버에 접속해 있어도 그 서버의 멤버에서 빠진다(버스) — 처리한 서버만 고쳐 길드 채팅이 계속 닿던 구멍(감사 O-18) */
SW_TEST_CASE( ChatLogicTest, GroupRemovalReachesTheMembersServer )
{
    MemoryServiceDatabase database;
    LocalServerBusBroker  broker;
    ChatFixture           rigA( database, &broker, kServerA, ChatTestUtil::makeOpenSettings() );
    ChatFixture           rigB( database, &broker, kServerB, ChatTestUtil::makeOpenSettings() );
    rigB._directory._listOnline = vector<AccountID>{ kBob };
    rigA.poll();
    rigB.poll();
    const string guildChannel = ChatChannelID::makeGuild( 7 );
    SW_REQUIRE_TRUE( rigB._service.addMember( kBob, guildChannel, kNow ) == ChatResult::Ok );
    SW_EXPECT_TRUE( rigB.history( kBob, guildChannel )._result == ChatResult::Ok );

    rigA._service.removeGroupMember( kBob, guildChannel ); // 추방을 처리한 서버는 A 다
    rigA.poll();
    rigB.poll();
    SW_EXPECT_TRUE( rigB.history( kBob, guildChannel )._result == ChatResult::NotMember );
}

/**
 * @brief [ChatLogicTest] 계정 삭제 → 채팅 키트에 그 계정의 기록 0: 보낸 기록과 보낸 사람 색인 · 그 TTL 색인 줄이 지워지고, 그 계정이 낀 귓속말 채널은 상대 기록까지 지워지며
 *        다른 계정의 월드 기록은 남는다. 보낸 사람 색인도 기록과 같은 기간에 TTL 규칙이 지운다(감사 P0-7)
 * @details 변이: 보낸 사람 색인 쓰기를 빼면 지운 계정의 월드 기록이 남고, 귓속말 채널 지우기를 빼면 상대가 보낸 귓속말이 남고,
 *          같은 날짜의 TTL 색인 줄을 쪽 안에서 한 번만 지우지 않으면 트랜잭션이 거절되어 진다(Alice 의 기록 둘이 같은 날짜다).
 */
SW_TEST_CASE( ChatLogicTest, AccountDeletionErasesSentHistory )
{
    MemoryServiceDatabase database;
    ChatFixture           fixture( database, nullptr, kServerA, ChatTestUtil::makeOpenSettings() );
    SW_REQUIRE_TRUE( fixture.join( kAlice ) == ChatResult::Ok );
    SW_REQUIRE_TRUE( fixture.join( kBob ) == ChatResult::Ok );
    SW_REQUIRE_TRUE( fixture.send( kAlice, "from alice" )._result == ChatResult::Ok );
    SW_REQUIRE_TRUE( fixture.send( kBob, "from bob" )._result == ChatResult::Ok );
    SW_REQUIRE_TRUE( fixture.whisper( kAlice, kBob, "psst" )._result == ChatResult::Ok );
    SW_REQUIRE_TRUE( fixture.whisper( kBob, kAlice, "reply" )._result == ChatResult::Ok );
    fixture.flush();
    const hashed_string& historyTable      = ChatLogic::getHistoryTable().getName();
    const hashed_string& senderTable       = ChatLogic::getSenderTable().getName();
    const hashed_string& senderExpiryTable = ChatLogic::getSenderIndexTable().getName();
    SW_REQUIRE_EQUAL( 4, database.countRecords( historyTable ) );
    SW_REQUIRE_EQUAL( 4, database.countRecords( senderTable ) );

    ChatTestUtil::finishParticipantBackfill( database );
    SW_REQUIRE_TRUE( ChatLogicTestAccess::deleteAccount( database, kAlice, kNow ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, database.countRecords( historyTable ) ); // Bob 의 월드 글만 남는다
    const ChatCompletion left = fixture.history( kBob );
    SW_REQUIRE_EQUAL( size_t( 1 ), left._listHistory.size() );
    SW_EXPECT_EQUAL( kBob, left._listHistory[0]._senderID );
    vector<ServiceRecord>                   listSender;
    StringBuilder<constant::buffer::kMax32> senderPrefix;
    senderPrefix.appendFormat( "%#/", ServiceKeyUtil::makeHex64( kAlice ) );
    SW_REQUIRE_TRUE( ServiceRecordReader::readPage( database, senderTable, senderPrefix.view(), "", 100, SortOrder::Ascending, listSender ).isOk() );
    SW_EXPECT_TRUE( listSender.empty() );
    SW_EXPECT_EQUAL( 1, database.countRecords( senderExpiryTable ) );                                         // Bob 의 줄만 남는다
    SW_EXPECT_TRUE( ChatLogicTestAccess::deleteAccount( database, kAlice, kNow ) == ServiceStoreResult::Ok ); // 멱등

    ServiceTTLRule              senderRule = ChatLogic::makeSenderTTLRule( 30 * kChatDay );
    ServiceTTLRule::SweepReport report;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( database, senderRule, kNow + 31 * kChatDay, 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, database.countRecords( senderTable ) );
    SW_EXPECT_EQUAL( 0, database.countRecords( senderExpiryTable ) );
}

/**
 * @brief [ChatLogicTest] 채팅 탈퇴 훅(판 2)은 받기만 한 귓속말 채널도 지운다. 지운 계정이 작은 쪽인 채널(Alice-Bob)과 큰 쪽인 채널(Alice-Carol)이 모두 사라지고 남의 채널(Bob-Carol)은 남는다
 * @details 판이 1 보다 커서 계정 키트가 이 수정 전에 탈퇴한 계정에도 한 번 다시 부른다(`LoginStoreLogicTest.RaisedDeletionListenerRunsAgainForDeletedAccounts`). 다시 불러도 같다.
 *          참여자 색인은 Alice 의 줄과 상대 쪽 짝 줄이 함께 지워져 Bob-Carol 의 줄 둘만 남는다.
 *          변이: 귓속말 채널을 보낸 사람 색인으로만 고르면 Alice 가 보낸 줄이 없어 두 채널이 남고, 판을 1 로 두면 지난 탈퇴 계정의 채널이 남는다.
 */
SW_TEST_CASE( ChatLogicTest, AccountDeletionErasesReceivedOnlyWhispers )
{
    MemoryServiceDatabase database;
    ChatFixture           fixture( database, nullptr, kServerA, ChatTestUtil::makeOpenSettings() );
    SW_REQUIRE_TRUE( fixture.whisper( kBob, kAlice, "to alice from bob" )._result == ChatResult::Ok );
    SW_REQUIRE_TRUE( fixture.whisper( kCarol, kAlice, "to alice from carol" )._result == ChatResult::Ok );
    SW_REQUIRE_TRUE( fixture.whisper( kCarol, kBob, "to bob" )._result == ChatResult::Ok );
    fixture.flush();
    const hashed_string& historyTable     = ChatLogic::getHistoryTable().getName();
    const hashed_string& participantTable = ChatLogic::getWhisperParticipantTable().getName();
    SW_REQUIRE_EQUAL( 3, database.countRecords( historyTable ) );
    SW_REQUIRE_EQUAL( 6, database.countRecords( participantTable ) ); // 채널 셋 × 참여자 둘을 기록과 같은 트랜잭션에 넣었다

    ChatTestUtil::finishParticipantBackfill( database );
    const AccountDeletionListenerMember<ChatLogic, &ChatLogic::deleteAccountWithQueue, ChatLogic::kAccountDeletionListenerVersion> listener{ &fixture._service }; // 키트가 등록하는 훅과 같은 꼴
    SW_EXPECT_TRUE( listener.getVersion() > IAccountDeletionListener::kFirstVersion );
    for ( int32 callIndex = 0; callIndex < 2; ++callIndex )
    {
        SW_REQUIRE_TRUE( listener.onAccountDeleted( database, kAlice, kNow ) == ServiceStoreResult::Ok );
        SW_EXPECT_EQUAL( 1, database.countRecords( historyTable ) );
        SW_EXPECT_EQUAL( 2, database.countRecords( participantTable ) );
        SW_EXPECT_TRUE( fixture.history( kBob, ChatChannelID::makeWhisper( kAlice, kBob ) )._listHistory.empty() );
        SW_EXPECT_TRUE( fixture.history( kCarol, ChatChannelID::makeWhisper( kAlice, kCarol ) )._listHistory.empty() );
        SW_EXPECT_EQUAL( size_t( 1 ), fixture.history( kBob, ChatChannelID::makeWhisper( kBob, kCarol ) )._listHistory.size() );
    }
}

/**
 * @brief [ChatLogicTest] 탈퇴 훅 뒤의 다음 update 는 아직 쓰지 않은 그 계정의 기록(보낸 월드 글, 받은 귓속말)을 대기열에서 빼고 쓴다. 남의 글과 남의 귓속말은 그대로 쓴다
 * @details 변이: update 가 탈퇴 계정 목록으로 대기열을 거르지 않으면 정리 뒤의 쓰기가 Alice 의 글 둘을 다시 남겨 기록이 4 개다.
 */
SW_TEST_CASE( ChatLogicTest, AccountDeletionDropsQueuedHistory )
{
    MemoryServiceDatabase database;
    ChatFixture           fixture( database, nullptr, kServerA, ChatTestUtil::makeOpenSettings() );
    SW_REQUIRE_TRUE( fixture.join( kAlice ) == ChatResult::Ok );
    SW_REQUIRE_TRUE( fixture.join( kBob ) == ChatResult::Ok );
    SW_REQUIRE_TRUE( fixture.send( kAlice, "from alice" )._result == ChatResult::Ok );
    SW_REQUIRE_TRUE( fixture.send( kBob, "from bob" )._result == ChatResult::Ok );
    SW_REQUIRE_TRUE( fixture.whisper( kBob, kAlice, "to alice" )._result == ChatResult::Ok );
    SW_REQUIRE_TRUE( fixture.whisper( kCarol, kBob, "to bob" )._result == ChatResult::Ok );
    SW_REQUIRE_EQUAL( 4, ChatTestUtil::getQueuedHistoryCount( fixture._service ) );

    ChatTestUtil::finishParticipantBackfill( database );
    SW_REQUIRE_TRUE( fixture._service.deleteAccountWithQueue( database, kAlice, kNow ) == ServiceStoreResult::Ok );
    fixture.flush();
    SW_EXPECT_EQUAL( 0, ChatTestUtil::getQueuedHistoryCount( fixture._service ) );
    SW_EXPECT_EQUAL( 2, database.countRecords( ChatLogic::getHistoryTable().getName() ) );
    const ChatCompletion world = fixture.history( kBob );
    SW_REQUIRE_EQUAL( size_t( 1 ), world._listHistory.size() );
    SW_EXPECT_EQUAL( kBob, world._listHistory[0]._senderID );
    SW_EXPECT_TRUE( fixture.history( kBob, ChatChannelID::makeWhisper( kAlice, kBob ) )._listHistory.empty() );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.history( kBob, ChatChannelID::makeWhisper( kBob, kCarol ) )._listHistory.size() );
}

/**
 * @brief [ChatLogicTest] 참여자 색인보다 먼저 쓴 귓속말 채널: 백필이 끝나기 전 탈퇴 정리는 아무것도 지우지 않고 Conflict 로 미루고, 백필이 채널마다 참여자 줄을 넣은 뒤에는 그 채널을 지운다.
 *        참여자 줄은 기록과 같은 기간에 TTL 규칙이 지운다
 * @details 변이: 백필 전 정리를 막지 않으면 옛 채널이 남고, 백필이 참여자 둘의 줄을 넣지 않으면 정리가 받기만 한 채널을 찾지 못하고,
 *          백필이 TTL 색인 줄을 넣지 않으면 쓸기 뒤에도 참여자 줄이 남는다.
 */
SW_TEST_CASE( ChatLogicTest, AccountDeletionWaitsForParticipantBackfill )
{
    MemoryServiceDatabase database;
    ChatFixture           fixture( database, nullptr, kServerA, ChatTestUtil::makeOpenSettings() );
    SW_REQUIRE_TRUE( fixture.whisper( kBob, kAlice, "to alice" )._result == ChatResult::Ok );
    SW_REQUIRE_TRUE( fixture.whisper( kCarol, kBob, "to bob" )._result == ChatResult::Ok );
    fixture.flush();
    const hashed_string& historyTable          = ChatLogic::getHistoryTable().getName();
    const hashed_string& participantTable      = ChatLogic::getWhisperParticipantTable().getName();
    const hashed_string& participantIndexTable = ChatLogic::getWhisperParticipantIndexTable().getName();
    // 색인보다 먼저 쓴 채널로 만든다
    SW_REQUIRE_TRUE( ServiceCommitRunner::erasePrefix( database, participantTable, "" ) == ServiceStoreResult::Ok );
    SW_REQUIRE_TRUE( ServiceCommitRunner::erasePrefix( database, participantIndexTable, "" ) == ServiceStoreResult::Ok );

    SW_EXPECT_TRUE( ChatLogicTestAccess::deleteAccount( database, kAlice, kNow ) == ServiceStoreResult::Conflict );
    SW_EXPECT_EQUAL( 2, database.countRecords( historyTable ) );

    ChatTestUtil::finishParticipantBackfill( database );
    SW_EXPECT_EQUAL( 4, database.countRecords( participantTable ) ); // 채널 둘 × 참여자 둘
    SW_REQUIRE_TRUE( ChatLogicTestAccess::deleteAccount( database, kAlice, kNow ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, database.countRecords( historyTable ) ); // Bob-Carol 만 남는다
    SW_EXPECT_EQUAL( 2, database.countRecords( participantTable ) );

    ServiceTTLRule              participantRule = ChatLogic::makeWhisperParticipantTTLRule( 30 * kChatDay );
    ServiceTTLRule::SweepReport report;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( database, participantRule, kNow + 31 * kChatDay, 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, database.countRecords( participantTable ) );
    SW_EXPECT_EQUAL( 0, database.countRecords( participantIndexTable ) );
}

/** @brief [ChatLogicTest] 채널 수 · 신고 문맥 수는 설정이 정한다 — 적지 않은 키트 설정은 읽지 못하고, 값이 없는 서비스 설정으로는 서지 않는다 */
SW_TEST_CASE( ChatLogicTest, ChannelAndReportLimitsAreRequired )
{
    // 빠진 칸의 초기값(0)은 반사의 `Min` 밖이라 읽기 공통 끝도 칸마다 알린다 — 빠졌다는 오류와 함께 난다.
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    OnlineServerKitEntry entry;
    entry._name     = "chat";
    entry._settings = R"({ "_bannedWordsFile": "", "_ignoredCharactersFile": "Config/Server/Online/ChatIgnoredCharacters.txt",
"_historyTTL": { "_expireAfterDays": 30, "_maxScanPerSweep": 5000, "_maxDeletePerSweep": 20000 },
"_spam": { "_refillInterval": 1000, "_repeatSpan": 10000, "_burstCount": 5, "_maxRepeatCount": 2 } })";
    ChatKitConfig kitConfig;
    SW_EXPECT_FALSE( entry.readSettings( kitConfig ) );

    SW_EXPECT_LOG( "ChatLogic.ChatLogicNoLimits" );
    MemoryServiceDatabase    database;
    MemoryServiceStore       store( &database );
    ServiceScheduler         scheduler;
    FakeDirectory            directory;
    test::MemoryCacheFixture cache;
    ChatLogic                service;
    scheduler.initialize( store, 1 );
    ChatLogic::Dependencies dependencies;
    dependencies._pStore          = &store;
    dependencies._pDirectory      = &directory;
    dependencies._pScheduler      = &scheduler;
    dependencies._pRouter         = &cache._router;
    ChatLogic::Desc settings      = makeChatSettings();
    settings._maxChannelPerMember = 0;
    SW_EXPECT_FALSE( service.initialize( dependencies, settings ) );
}

SW_TEST_FILE_END()
