// GuildLogicTest — 길드 로직(메모리 저장소): 만들기 · 이름 유일, 초대 · 수락 · 만료 · 정원, 떠나기 · 해산, 내보내기 · 역할 · 길드장 넘기기, 공지, 창고(맡기기 · 꺼내기 · 멱등 · 해산 막기,
// 이전 불가 자산의 맡긴 사람별 몫 · 꺼내기 허용 · 떠날 때 돌려주기),
// 공개 길드 신청, 경험치 · 레벨, 알림과 이벤트, 저장소 실패. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Game/Framework/Kits/Feature/Online/Social/Server/GuildLogic.h"
#include "Game/Framework/Kits/Feature/Online/Social/Server/GuildStoreRecord.h"
#include "Game/Framework/Kits/Feature/Online/Social/Server/SocialLogic.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountNameIndex.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceReadSetConnection.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Kits/Feature/Online/OnlineCore/Server/ServiceIdempotencyTestAccess.h"
#include "Unit/Game/Framework/Kits/Feature/Online/Social/Server/SocialTestPolicy.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/Server/LedgerTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Server/OnlineRuntimeFixture.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineCompletionTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/MemoryServiceDatabaseTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/ServiceStoreEntryTestUtil.h"

SW_TEST_FILE_BEGIN( TestGuildLogic )

using namespace sw;

namespace
{
    /** @struct GuildLogicTestAccess @brief `GuildLogic` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GuildLogicTestAccess
    {
        static constexpr const utf8* kComputeLevel = "computeLevel";

        static int32 computeLevel( const GuildLogic& self, int64 experience ) { return test::ReflectedMethod<int32( int64 )>::call( self, kComputeLevel, experience ); }
    };

    constexpr AccountID        kMaster  = 1;
    constexpr AccountID        kOfficer = 2;
    constexpr AccountID        kMember  = 3;
    constexpr AccountID        kOutside = 4;
    constexpr AccountID        kGhost   = 999999; ///< 이름 색인에 없는 계정(가입한 적 없거나 탈퇴했다)
    constexpr UnixMilliseconds kNow{ 1700000000000ll };

    /** @brief "cur.gem" 만 이전 불가(유료 재화)인 정책입니다. */
    class PaidGemPolicy final : public ILedgerPolicy
    {
    public:
        int64 getBalanceCap( string_view /*assetID*/ ) const override { return 0; }
        bool  isTransferable( string_view assetID ) const override { return assetID != "cur.gem"; }
    };

    /** @brief "gem." 으로 시작하는 자산만 이전 불가인 정책입니다(맡긴 사람별 몫을 여러 자산으로 채운다). */
    class GemPrefixPolicy final : public ILedgerPolicy
    {
    public:
        int64 getBalanceCap( string_view /*assetID*/ ) const override { return 0; }
        bool  isTransferable( string_view assetID ) const override { return assetID.substr( 0, 4 ) != "gem."; }
    };

    /** @brief 모든 자산이 이전 가능인 정책입니다. */
    class AllTransferablePolicy final : public ILedgerPolicy
    {
    public:
        int64 getBalanceCap( string_view /*assetID*/ ) const override { return 0; }
        bool  isTransferable( string_view /*assetID*/ ) const override { return true; }
    };

    /** @brief 모든 자산이 이전 불가인 정책입니다. */
    class DenyAllTransferPolicy final : public ILedgerPolicy
    {
    public:
        int64 getBalanceCap( string_view /*assetID*/ ) const override { return 0; }
        bool  isTransferable( string_view /*assetID*/ ) const override { return false; }
    };

    /** @brief 초대 대상 확인용 이름 색인입니다. id 로는 `kGhost` 만 없고, 표시 이름은 "officer" · "outside" 만 있습니다. */
    class GuildTestNameIndex final : public IAccountNameIndex
    {
    public:
        ServiceStoreResult readIdentityByDisplayName( IServiceStoreConnection& /*connection*/, string_view displayName, AccountIdentity& outIdentity ) const override
        {
            if ( displayName != "officer" && displayName != "outside" )
                return ServiceStoreResult::NotFound;
            outIdentity._accountID = displayName == "officer" ? kOfficer : kOutside;
            return ServiceStoreResult::Ok;
        }
        ServiceStoreResult readIdentity( IServiceStoreConnection& /*connection*/, AccountID accountID, AccountIdentity& outIdentity ) const override
        {
            if ( accountID == kGhost )
                return ServiceStoreResult::NotFound;
            outIdentity._accountID = accountID;
            return ServiceStoreResult::Ok;
        }
    };

    const IAccountNameIndex& getGuildTestNameIndex()
    {
        static const GuildTestNameIndex s_nameIndex;
        return s_nameIndex;
    }

    const ILedgerPolicy& getAllTransferablePolicy()
    {
        static const AllTransferablePolicy s_policy;
        return s_policy;
    }

    /** @brief 이벤트를 모읍니다. */
    struct GuildEventSink
    {
        vector<GuildLogic::Event> _listEvent{};

        void onEvent( const GuildLogic::Event& event ) { _listEvent.push_back( event ); }
    };

    struct GuildFixture
    {
        MemoryServiceDatabase _database;
        MemoryServiceStore    _store;
        GuildLogic            _service;
        GuildEventSink        _sink;
        uint64                _nextTag{ 1 };

        /** @param ledgerPolicy 원장 정책이다. 기본은 모든 자산이 이전 가능인 정책이다(공용 창고만 쓰는 케이스). */
        explicit GuildFixture( const ILedgerPolicy& ledgerPolicy = getAllTransferablePolicy(), const GuildSettings& policy = test::SocialTestPolicy::makeGuild() )
            : _database{}
            , _store{ &_database }
            , _service{}
            , _sink{}
        {
            _service.initialize( &_store, policy, ledgerPolicy, &getGuildTestNameIndex() );
            _service.registerEventDelegate( SW_DELEGATE_METHOD( GuildLogic::EventDelegate, &GuildEventSink::onEvent, &_sink ) );
        }

        GuildCompletion run( GuildOperation operation, AccountID accountID, AccountID targetID = kInvalidAccountID, string_view text = "", uint64 guildID = 0, UnixMilliseconds now = kNow )
        {
            GuildRequest request;
            request._operation = operation;
            request._accountID = accountID;
            request._targetID  = targetID;
            request._text      = string( text );
            request._guildID   = guildID;
            request._now       = now;
            return runRequest( request );
        }

        GuildCompletion runRequest( const GuildRequest& request )
        {
            const uint64 tag = _nextTag++;
            _service.submit( request, tag );
            while ( _store.pollCompletions() > 0 )
            {
            }
            return test::OnlineCompletionTestUtil::takeSingle<GuildCompletion>( _service, tag );
        }

        /** @brief 창고 한 쪽을 읽습니다. @p cursor 는 앞 쪽의 `_storageNextCursor` 이고 처음은 빈 커서입니다. */
        GuildCompletion listStorage( AccountID accountID, const GuildStorageCursor& cursor = GuildStorageCursor{}, int32 maxCount = GuildLimit::kMaxStoragePage )
        {
            GuildRequest request;
            request._operation       = GuildOperation::ListStorage;
            request._accountID       = accountID;
            request._storageCursor   = cursor;
            request._storageMaxCount = maxCount;
            request._now             = kNow;
            return runRequest( request );
        }

        SocialServiceResult setRole( AccountID accountID, AccountID targetID, GuildRole role )
        {
            GuildRequest request;
            request._operation = GuildOperation::SetRole;
            request._accountID = accountID;
            request._targetID  = targetID;
            request._role      = role;
            request._now       = kNow;
            return runRequest( request )._result;
        }

        GuildCompletion transfer( GuildOperation operation, AccountID accountID, int64 amount, string_view journalKey, string_view assetID = "cur.gold",
                                  AccountID depositorID = kInvalidAccountID )
        {
            GuildRequest request;
            request._operation   = operation;
            request._accountID   = accountID;
            request._assetID     = LedgerAssetID::parseOrEmpty( assetID );
            request._amount      = amount;
            request._journalKey  = string( journalKey );
            request._depositorID = depositorID;
            request._now         = kNow;
            return runRequest( request );
        }

        /** @brief 꺼내기 허용을 주거나(GrantWithdrawal) 거둡니다(RevokeWithdrawal). @p keyLow 는 멱등 키(하위 64 비트)이며 0 이면 키가 없습니다. */
        SocialServiceResult setGrant( GuildOperation operation, AccountID accountID, AccountID targetID, int64 amount, uint64 keyLow, string_view assetID = "cur.gem" )
        {
            GuildRequest request;
            request._operation      = operation;
            request._accountID      = accountID;
            request._targetID       = targetID;
            request._assetID        = LedgerAssetID::parseOrEmpty( assetID );
            request._amount         = amount;
            request._idempotencyKey = NetIdempotencyKey{ 0, keyLow };
            request._now            = kNow;
            return runRequest( request )._result;
        }

        /** @brief 분개 키를 붙인 떠나기(@p targetID 없음)나 내보내기입니다. 맡긴 몫을 돌려줄 때 키가 필요합니다. */
        GuildCompletion completeKeyed( GuildOperation operation, AccountID accountID, AccountID targetID, string_view journalKey )
        {
            GuildRequest request;
            request._operation  = operation;
            request._accountID  = accountID;
            request._targetID   = targetID;
            request._journalKey = string( journalKey );
            request._now        = kNow;
            return runRequest( request );
        }
        SocialServiceResult runKeyed( GuildOperation operation, AccountID accountID, AccountID targetID, string_view journalKey )
        {
            return completeKeyed( operation, accountID, targetID, journalKey )._result;
        }

        /** @brief 완료가 알린 잔액 변경이 @p accountID 하나이고 그 값이 원장의 지금 잔액과 같은지 봅니다. */
        bool isOnlyBalanceChange( const GuildCompletion& completion, AccountID accountID, string_view assetID = "cur.gold" )
        {
            return completion._listBalanceChange.size() == 1 && completion._listBalanceChange[0]._accountID == accountID &&
                   completion._listBalanceChange[0]._balance._amount == getBalanceOf( accountID, assetID );
        }

        SocialServiceResult setOpen( AccountID accountID, bool bOpen )
        {
            GuildRequest request;
            request._operation = GuildOperation::SetJoinPolicy;
            request._accountID = accountID;
            request._bOpen     = bOpen ? SW_TRUE : SW_FALSE;
            request._now       = kNow;
            return runRequest( request )._result;
        }

        /** @brief 길드장 · 임원 · 멤버 셋의 길드를 만들고 알림 · 이벤트를 비웁니다. 길드 id 입니다. */
        uint64 makeGuild()
        {
            const uint64 guildID = run( GuildOperation::Create, kMaster, kInvalidAccountID, "Guild" )._info._guildID;
            SW_EXPECT_TRUE( guildID != 0 );
            for ( const AccountID accountID : { kOfficer, kMember } )
            {
                SW_EXPECT_TRUE( run( GuildOperation::Invite, kMaster, accountID )._result == SocialResult::Ok );
                SW_EXPECT_TRUE( run( GuildOperation::Accept, accountID, kInvalidAccountID, "", guildID )._result == SocialResult::Ok );
            }
            SW_EXPECT_TRUE( setRole( kMaster, kOfficer, GuildRole::Officer ) == SocialResult::Ok );
            clearSignals();
            return guildID;
        }

        /** @brief 활동 요청(조회 · 출석 · 납품 · 버프 · 거점)입니다. 납품은 @p journalKey 가 멱등 키입니다. */
        GuildCompletion act( GuildOperation operation, AccountID accountID, string_view id = "", UnixMilliseconds now = kNow, int64 amount = 0, string_view journalKey = "" )
        {
            GuildRequest request;
            request._operation  = operation;
            request._accountID  = accountID;
            request._text       = string( id );
            request._amount     = amount;
            request._journalKey = string( journalKey );
            request._now        = now;
            return runRequest( request );
        }

        GuildCompletion donate( AccountID accountID, int64 amount, string_view journalKey, UnixMilliseconds now = kNow )
        {
            return act( GuildOperation::Donate, accountID, "", now, amount, journalKey );
        }

        /** @brief 임원 · 길드장이 거점을 걸 수 있게 만든 둘째 길드입니다. 길드장은 `kOutside` 입니다. */
        uint64 makeOtherGuild()
        {
            const uint64 guildID = run( GuildOperation::Create, kOutside, kInvalidAccountID, "Other" )._info._guildID;
            SW_EXPECT_TRUE( guildID != 0 );
            clearSignals();
            return guildID;
        }

        void clearSignals()
        {
            vector<SocialNotification> listNotification;
            _service.pollNotifications( listNotification );
            _sink._listEvent.clear();
        }

        void grant( AccountID accountID, int64 amount, string_view assetID = "cur.gold" )
        {
            StringBuilder<constant::buffer::kMax128> journalKey;
            journalKey.appendFormat( "test/grant/%#/%#/%#", assetID, accountID, amount );
            test::LedgerTestUtil::grant( _database, getAllTransferablePolicy(), accountID, assetID, amount, journalKey.view() );
        }

        int64 getBalanceOf( AccountID accountID, string_view assetID = "cur.gold" ) { return test::LedgerTestUtil::readAccountBalance( _database, accountID, assetID ); }
    };

    /** @brief 저장소에 @p ownerID 가 @p otherID 를 막은 관계 줄(`social_link` `<주인>/<상대>`)을 넣습니다. 친구 키트의 막기와 같은 줄이다. */
    void putBlock( MemoryServiceDatabase& database, AccountID ownerID, AccountID otherID )
    {
        StringBuilder<constant::buffer::kMax64> key;
        key.appendFormat( "%#/%#", ServiceKeyUtil::makeHex64( ownerID ), ServiceKeyUtil::makeHex64( otherID ) );
        SocialLinkStoreRecord record;
        record._state = SocialLinkState::Blocked;
        record._since = kNow;
        ServiceTransaction transaction;
        transaction.put( SocialLogic::getLinkTable(), key.view(), record );
        SW_EXPECT_TRUE( database.commit( transaction ) == ServiceStoreResult::Ok );
    }

    /** @brief @p table 의 키 중 `/` 로 나뉜 칸 하나가 계정 @p accountID(16진)와 같은 것의 수입니다(길드 id 와 계정 id 의 16진이 같아도 칸 위치로 가린다). */
    int32 countAccountField( MemoryServiceDatabase& database, const hashed_string& table, AccountID accountID, int32 fieldIndex )
    {
        vector<ServiceRecord> listRecord;
        SW_EXPECT_TRUE( ServiceStoreTestAccess::listRecords( database, table, { "", "", 1000 }, listRecord ) == ServiceStoreResult::Ok );
        const string     accountHex = ServiceKeyUtil::makeHex64( accountID );
        constexpr size_t kWidth     = static_cast<size_t>( ServiceKeyUtil::kHexWidth );
        int32            count      = 0;
        for ( const ServiceRecord& record : listRecord )
        {
            const size_t offset = static_cast<size_t>( fieldIndex ) * ( kWidth + 1 );
            count += record._key.size() >= offset + kWidth && record._key.compare( offset, kWidth, accountHex ) == 0 ? 1 : 0;
        }
        return count;
    }

    /**
     * @brief 저장소 앞(front)입니다. 일을 맡자마자 연결 @p connection 에서 돌리고, `pollCompletions` 가 완료를 부릅니다.
     * @details 연결을 바꿔 끼울 수 있어 "읽기와 커밋 사이" 에 다른 서버의 일을 끼울 수 있다(메모리 저장소의 앞은 데이터베이스에 직접 붙는다).
     */
    class ConnectionServiceStore final : public ServiceStore
    {
    public:
        explicit ConnectionServiceStore( IServiceStoreConnection& connection )
            : _connection{ connection }
        {
        }

        void submit( unique_ptr<ServiceStoreJob> job ) override
        {
            job->execute( _connection, _commitContext );
            _listDone.push_back( std::move( job ) );
        }
        int32 pollCompletions() override
        {
            vector<unique_ptr<ServiceStoreJob>> listDone = std::move( _listDone );
            _listDone.clear();
            for ( const unique_ptr<ServiceStoreJob>& job : listDone )
            {
                job->complete();
            }
            return static_cast<int32>( listDone.size() );
        }
        int32 getPendingCount() const override { return static_cast<int32>( _listDone.size() ); }
        void  shutdown() override {}

    private:
        IServiceStoreConnection&            _connection;
        vector<unique_ptr<ServiceStoreJob>> _listDone{};
    };

    /** @brief 첫 커밋 바로 앞에 다른 서버(같은 데이터베이스에 붙은 @p otherServer)의 일 @p cut 을 한 번 끼워 넣는 연결입니다. */
    template <typename TCut>
    class InterleavingConnection final : public IServiceStoreConnection
    {
    public:
        InterleavingConnection( GuildFixture& otherServer, TCut cut )
            : _otherServer{ otherServer }
            , _cut{ std::move( cut ) }
        {
        }

        ServiceStoreResult readRecord( const hashed_string& table, string_view key, ServiceRecord& outRecord ) override
        {
            return _otherServer._database.readRecord( table, key, outRecord );
        }

    protected:
        ServiceStoreResult listRecords( const hashed_string& table, const ServiceListQuery& query, vector<ServiceRecord>& outListRecord ) override
        {
            return ServiceStoreTestAccess::listRecords( _otherServer._database, table, query, outListRecord );
        }
        ServiceStoreResult commit( const ServiceTransaction& transaction, ServiceCommitResult* pOutInfo ) override
        {
            if ( _cutCount == 0 )
            {
                ++_cutCount;
                _cut();
            }
            return ServiceCommitRunner::commitOnce( _otherServer._database, transaction, pOutInfo );
        }

    private:
        GuildFixture& _otherServer;
        TCut          _cut;
        int32         _cutCount{ 0 };
    };

    /** @brief 두 번째 길드 서비스(서버)가 @p connection 으로 요청 하나를 처리한 완료입니다. @p ledgerPolicy 는 첫 서버와 같은 것을 준다(같은 화폐 카탈로그). */
    GuildCompletion runOnSecondServer( IServiceStoreConnection& connection, const GuildRequest& request, const ILedgerPolicy& ledgerPolicy = getAllTransferablePolicy() )
    {
        ConnectionServiceStore store( connection );
        GuildLogic             service;
        service.initialize( &store, test::SocialTestPolicy::makeGuild(), ledgerPolicy, &getGuildTestNameIndex() );
        service.submit( request, 1 );
        while ( store.pollCompletions() > 0 )
        {
        }
        vector<GuildCompletion> listCompletion;
        service.takeCompletions( listCompletion );
        service.shutdown();
        SW_EXPECT_EQUAL( size_t( 1 ), listCompletion.size() );
        return listCompletion.empty() ? GuildCompletion{} : std::move( listCompletion[0] );
    }

    /** @brief 서비스 레코드를 저장소에 바로 씁니다 — API 로는 만들 수 없는 "상한 한 쪽보다 많은" 상태를 세운다(옛 데이터 · 다른 판 서버 · 불변식이 깨진 뒤). */
    struct GuildRawRecord
    {
        static string makePairKey( uint64 first, uint64 second )
        {
            StringBuilder<constant::buffer::kMax64> key;
            key.appendFormat( "%#/%#", ServiceKeyUtil::makeHex64( first ), ServiceKeyUtil::makeHex64( second ) );
            return key.toString();
        }

        static void commit( MemoryServiceDatabase& database, const ServiceTransaction& transaction ) { SW_REQUIRE_TRUE( database.commit( transaction ) == ServiceStoreResult::Ok ); }

        static void putApplication( MemoryServiceDatabase& database, const string& key, UnixMilliseconds applied, UnixMilliseconds expires )
        {
            GuildApplicationStoreRecord record;
            record._applied = applied;
            record._expires = expires;
            ServiceTransaction transaction;
            transaction.put( GuildLogic::getApplicationTable(), key, record );
            commit( database, transaction );
        }

        static void putGrant( MemoryServiceDatabase& database, const string& key, int64 remaining )
        {
            GuildGrantStoreRecord record;
            record._remaining = remaining;
            ServiceTransaction transaction;
            transaction.put( GuildLogic::getGrantTable(), key, record );
            commit( database, transaction );
        }

        static void putDepositor( MemoryServiceDatabase& database, const string& key, AccountID depositorID )
        {
            ServiceTransaction transaction;
            transaction.put( GuildLogic::getDepositorTable(), key, depositorID );
            commit( database, transaction );
        }

        /** @brief @p depositorID 가 @p granteeID 에게 준 허용 @p count 개(자산 `cur.g100` 부터)를 서비스를 거치지 않고 넣습니다. 그 허용들의 키 앞부분입니다. */
        static string putGrants( MemoryServiceDatabase& database, uint64 guildID, AccountID depositorID, AccountID granteeID, int32 count )
        {
            StringBuilder<constant::buffer::kMax128> prefixBuilder;
            prefixBuilder.appendFormat( "%#/%#/", makePairKey( guildID, depositorID ), ServiceKeyUtil::makeHex64( granteeID ) );
            const string prefix( prefixBuilder.view() );
            for ( int32 index = 0; index < count; ++index )
            {
                StringBuilder<constant::buffer::kMax128> keyBuilder;
                keyBuilder.appendFormat( "%#cur.g%#", prefix, 100 + index );
                putGrant( database, keyBuilder.toString(), 1 );
            }
            return prefix;
        }

        static int32 countPrefix( MemoryServiceDatabase& database, const hashed_string& table, const string& prefix )
        {
            int32                    count  = 0;
            const ServiceStoreResult listed = ServiceRecordReader::visitAll( database, table, prefix, 64, [&]( const ServiceRecord& )
            {
                ++count;
                return true;
            } );
            SW_EXPECT_TRUE( listed == ServiceStoreResult::Ok );
            return count;
        }
    };
} // namespace

/** @brief [GuildLogicTest] 만들기: id 는 차례대로, 만든 사람이 길드장이고 Joined 이벤트가 난다. 이름은 대소문자를 무시하고 유일하며 한 계정은 한 길드에만 든다 */
SW_TEST_CASE( GuildLogicTest, CreateRegistersUniqueNames )
{
    GuildFixture          fixture;
    const GuildCompletion created = fixture.run( GuildOperation::Create, kMaster, kInvalidAccountID, "Dragons" );
    SW_EXPECT_TRUE( created._result == SocialResult::Ok );
    SW_EXPECT_EQUAL( uint64( 1 ), created._info._guildID );
    SW_EXPECT_EQUAL( string( "Dragons" ), created._info._name );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._sink._listEvent.size() );
    SW_EXPECT_TRUE( fixture._sink._listEvent[0]._type == GuildLogic::Event::Type::Joined );

    const GuildCompletion got = fixture.run( GuildOperation::Get, kMaster );
    SW_EXPECT_EQUAL( kMaster, got._info._masterID );
    SW_EXPECT_EQUAL( 1, got._info._memberCount );
    SW_REQUIRE_EQUAL( size_t( 1 ), got._info._listMember.size() );
    SW_EXPECT_TRUE( got._info._listMember[0]._role == GuildRole::Master );
    SW_EXPECT_EQUAL( kNow.count(), got._info._listMember[0]._joined.count() );

    SW_EXPECT_TRUE( fixture.run( GuildOperation::Create, kMaster, kInvalidAccountID, "Other" )._result == SocialResult::AlreadyInGuild );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Create, kMember, kInvalidAccountID, "dRAGONS" )._result == SocialResult::GuildNameTaken );
    SW_EXPECT_EQUAL( uint64( 2 ), fixture.run( GuildOperation::Create, kMember, kInvalidAccountID, "용의 둥지" )._info._guildID );

    SW_EXPECT_TRUE( fixture.run( GuildOperation::Get, kOutside )._result == SocialResult::NotInGuild );
}

/** @brief [GuildLogicTest] 이름 규칙: 1 ~ 24 바이트, 앞뒤 공백 · 제어 문자 · 깨진 UTF-8 은 안 된다 */
SW_TEST_CASE( GuildLogicTest, NameRules )
{
    SW_EXPECT_TRUE( GuildLogic::isValidName( "Dragons 2" ) );
    SW_EXPECT_TRUE( GuildLogic::isValidName( string( static_cast<size_t>( GuildLimit::kMaxNameSize ), 'x' ) ) );
    SW_EXPECT_FALSE( GuildLogic::isValidName( string( static_cast<size_t>( GuildLimit::kMaxNameSize ) + 1, 'x' ) ) );
    SW_EXPECT_FALSE( GuildLogic::isValidName( "" ) );
    SW_EXPECT_FALSE( GuildLogic::isValidName( " lead" ) );
    SW_EXPECT_FALSE( GuildLogic::isValidName( "trail " ) );
    SW_EXPECT_FALSE( GuildLogic::isValidName( "tab\tname" ) );
    SW_EXPECT_FALSE( GuildLogic::isValidName( "bad\xFFutf8" ) );
}

/** @brief [GuildLogicTest] TTL 규칙: 만료된 초대는 기간 뒤에 지우고, 다시 보내 늦춰진 초대는 낡은 색인 줄로 지우지 않는다(감사 O-9) */
SW_TEST_CASE( GuildLogicTest, ExpiredInvitesAreSwept )
{
    GuildFixture fixture;
    (void)fixture.makeGuild();
    const hashed_string& inviteTable = GuildLogic::getInviteTable().getName();
    const hashed_string& expiryTable = GuildLogic::getInviteExpiryTable().getName();
    // makeGuild 의 초대 둘은 수락돼 초대는 지워졌지만 색인 줄은 남는다(TTL 색인은 줄을 따로 지우지 않고 쓸기가 원본 없는 줄을 지운다)
    SW_REQUIRE_EQUAL( 0, fixture._database.countRecords( inviteTable ) );
    SW_REQUIRE_EQUAL( 2, fixture._database.countRecords( expiryTable ) );
    SW_REQUIRE_TRUE( fixture.run( GuildOperation::Invite, kOfficer, kOutside )._result == SocialResult::Ok );
    SW_REQUIRE_TRUE( fixture.run( GuildOperation::Invite, kOfficer, kOutside, "", 0, kNow + Duration::fromMilliseconds( 1000 ) )._result == SocialResult::Ok ); // 다시 보내 만료가 늦춰졌다
    SW_REQUIRE_EQUAL( 1, fixture._database.countRecords( inviteTable ) );
    SW_REQUIRE_EQUAL( 4, fixture._database.countRecords( expiryTable ) );

    ServiceTTLRule              rule = GuildLogic::makeInviteTTLRule( sw::Duration::fromSeconds( 1 ) );
    ServiceTTLRule::SweepReport report;
    const UnixMilliseconds      firstExpiry = kNow + test::SocialTestPolicy::kWeek;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, firstExpiry + Duration::fromMilliseconds( 1500 ), 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, report._deletedCount );
    SW_EXPECT_EQUAL( 1, fixture._database.countRecords( inviteTable ) );
    SW_EXPECT_EQUAL( 1, fixture._database.countRecords( expiryTable ) ); // 낡은 줄(수락된 초대 둘 · 다시 보내기 전 줄)만 지웠다
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, firstExpiry + Duration::fromMilliseconds( 3000 ), 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, report._deletedCount );
    SW_EXPECT_EQUAL( 0, fixture._database.countRecords( inviteTable ) );
    SW_EXPECT_EQUAL( 0, fixture._database.countRecords( expiryTable ) );
}

/** @brief [GuildLogicTest] TTL 규칙: 만료된 가입 신청은 기간 뒤에 지우고, 다시 낸 신청은 낡은 색인 줄로 지우지 않는다(감사 O-9 — 해산한 길드의 신청은 runApply 가 다시 돌지 않는다) */
SW_TEST_CASE( GuildLogicTest, ExpiredApplicationsAreSwept )
{
    GuildFixture fixture;
    const uint64 guildID = fixture.makeGuild();
    SW_REQUIRE_TRUE( fixture.setOpen( kMaster, true ) == SocialResult::Ok );
    constexpr AccountID kLate = 900;
    SW_REQUIRE_TRUE( fixture.run( GuildOperation::Apply, kOutside, kInvalidAccountID, "", guildID )._result == SocialResult::Ok );
    SW_REQUIRE_TRUE( fixture.run( GuildOperation::Apply, kLate, kInvalidAccountID, "", guildID )._result == SocialResult::Ok );
    SW_REQUIRE_TRUE( fixture.run( GuildOperation::Apply, kLate, kInvalidAccountID, "", guildID, kNow + Duration::fromMilliseconds( 1000 ) )._result == SocialResult::Ok ); // 다시 내 만료가 늦춰졌다
    const hashed_string& applicationTable = GuildLogic::getApplicationTable().getName();
    const hashed_string& expiryTable      = GuildLogic::getApplicationExpiryTable().getName();
    const hashed_string& reverseTable     = GuildLogic::getAccountApplicationTable().getName();
    SW_REQUIRE_EQUAL( 2, fixture._database.countRecords( applicationTable ) );
    SW_REQUIRE_EQUAL( 2, fixture._database.countRecords( reverseTable ) );
    SW_REQUIRE_EQUAL( 3, fixture._database.countRecords( expiryTable ) );

    ServiceTTLRule              rule = GuildLogic::makeApplicationTTLRule( sw::Duration::fromSeconds( 1 ) );
    ServiceTTLRule::SweepReport report;
    const UnixMilliseconds      firstExpiry = kNow + test::SocialTestPolicy::kWeek;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, firstExpiry + Duration::fromMilliseconds( 1500 ), 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, report._deletedCount ); // 처음 신청만 기간이 지났다
    SW_EXPECT_EQUAL( 1, fixture._database.countRecords( applicationTable ) );
    SW_EXPECT_EQUAL( 1, fixture._database.countRecords( expiryTable ) );  // 다시 낸 신청의 낡은 줄도 지웠다
    SW_EXPECT_EQUAL( 1, fixture._database.countRecords( reverseTable ) ); // 지운 신청의 역색인도 같은 트랜잭션에서 지웠다
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, firstExpiry + Duration::fromMilliseconds( 3000 ), 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, report._deletedCount );
    SW_EXPECT_EQUAL( 0, fixture._database.countRecords( applicationTable ) );
    SW_EXPECT_EQUAL( 0, fixture._database.countRecords( expiryTable ) );
    SW_EXPECT_EQUAL( 0, fixture._database.countRecords( reverseTable ) );
}

/** @brief [GuildLogicTest] 초대 · 수락: 임원 이상만 초대하고, 자신 · 다른 길드 사람 · 없는 계정은 초대할 수 없다. 초대 없는 수락 · 만료된 수락은 지고, 수락하면 알림 · 이벤트가 난다 */
SW_TEST_CASE( GuildLogicTest, InviteAndAccept )
{
    GuildFixture fixture;
    const uint64 guildID = fixture.makeGuild();

    SW_EXPECT_TRUE( fixture.run( GuildOperation::Invite, kMember, kOutside )._result == SocialResult::NotAllowed );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Invite, kOfficer, kOfficer )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Invite, kOfficer, kInvalidAccountID )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Invite, kOfficer, kMember )._result == SocialResult::AlreadyInGuild );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Invite, kOutside, kMember )._result == SocialResult::NotInGuild );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Invite, kOfficer, kGhost )._result.hasError( OnlineError::kNotFound ) );
    SW_EXPECT_EQUAL( 0, fixture._database.countRecords( GuildLogic::getInviteTable().getName() ) );

    SW_EXPECT_TRUE( fixture.run( GuildOperation::Accept, kOutside, kInvalidAccountID, "", guildID )._result.hasError( OnlineError::kNotFound ) );

    SW_EXPECT_TRUE( fixture.run( GuildOperation::Invite, kOfficer, kOutside )._result == SocialResult::Ok );
    vector<SocialNotification> listNotification;
    fixture._service.pollNotifications( listNotification );
    SW_REQUIRE_EQUAL( size_t( 1 ), listNotification.size() );
    SW_EXPECT_TRUE( listNotification[0]._type == SocialNotificationType::GuildInvited );
    SW_EXPECT_EQUAL( kOutside, listNotification[0]._recipientID );
    SW_EXPECT_EQUAL( guildID, listNotification[0]._guildID );

    const UnixMilliseconds expired = kNow + test::SocialTestPolicy::kWeek;
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Accept, kOutside, kInvalidAccountID, "", guildID, expired )._result == SocialResult::InviteExpired );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Accept, kOutside, kInvalidAccountID, "", guildID, expired - Duration::fromMilliseconds( 1 ) )._result == SocialResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._sink._listEvent.size() );
    SW_EXPECT_TRUE( fixture._sink._listEvent[0]._type == GuildLogic::Event::Type::Joined );
    SW_EXPECT_EQUAL( kOutside, fixture._sink._listEvent[0]._accountID );

    listNotification.clear();
    fixture._service.pollNotifications( listNotification );
    SW_EXPECT_EQUAL( size_t( 3 ), listNotification.size() ); // 들어온 사람을 뺀 멤버 셋이 GuildChanged 를 받는다
    SW_EXPECT_EQUAL( 4, fixture.run( GuildOperation::Get, kMaster )._info._memberCount );

    SW_EXPECT_TRUE( fixture.run( GuildOperation::Accept, kOutside, kInvalidAccountID, "", guildID )._result == SocialResult::AlreadyInGuild );
}

/**
 * @brief [GuildLogicTest] 초대의 차단: 대상이 초대한 사람을 막았으면 쓰지도 알리지도 않고 Ok 로 답한다(막음을 드러내지 않는다). 초대한 사람이 막은 대상은 YouBlocked 다.
 *        막지 않은 대상은 그대로 초대된다
 * @details 변이: 차단을 보지 않던 때는 막은 사람에게도 초대와 알림이 갔다.
 */
SW_TEST_CASE( GuildLogicTest, InviteHonorsTheBlockList )
{
    GuildFixture fixture;
    (void)fixture.makeGuild();
    constexpr AccountID kBlocker = 5;
    putBlock( fixture._database, kOutside, kOfficer ); // 바깥 사람이 임원을 막았다
    putBlock( fixture._database, kOfficer, kBlocker ); // 임원이 다른 사람을 막았다

    SW_EXPECT_TRUE( fixture.run( GuildOperation::Invite, kOfficer, kOutside )._result == SocialResult::Ok );
    SW_EXPECT_EQUAL( 0, fixture._database.countRecords( GuildLogic::getInviteTable().getName() ) );
    vector<SocialNotification> listNotification;
    fixture._service.pollNotifications( listNotification );
    SW_EXPECT_TRUE( listNotification.empty() );

    SW_EXPECT_TRUE( fixture.run( GuildOperation::Invite, kOfficer, kBlocker )._result == SocialResult::YouBlocked );
    SW_EXPECT_EQUAL( 0, fixture._database.countRecords( GuildLogic::getInviteTable().getName() ) );

    putBlock( fixture._database, kMember, kOfficer ); // 길드에 든 사람이 막았어도 막지 않았을 때와 같은 답이다(답으로 막음을 알아내지 못한다)
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Invite, kOfficer, kMember )._result == SocialResult::AlreadyInGuild );

    SW_EXPECT_TRUE( fixture.run( GuildOperation::Invite, kMaster, kOutside )._result == SocialResult::Ok ); // 바깥 사람이 막지 않은 길드장의 초대는 들어간다
    SW_EXPECT_EQUAL( 1, fixture._database.countRecords( GuildLogic::getInviteTable().getName() ) );
}

/** @brief [GuildLogicTest] 이름으로 초대: id 초대와 같은 판정이다. 없는 이름은 NotFound, 빈 이름 · 자기 이름은 Invalid, 나를 막은 사람에게는 Ok 로 답하고 아무것도 쓰지 않는다 */
SW_TEST_CASE( GuildLogicTest, InviteByDisplayName )
{
    GuildFixture fixture;
    const uint64 guildID = fixture.makeGuild();

    SW_EXPECT_TRUE( fixture.run( GuildOperation::Invite, kOfficer, kInvalidAccountID, "nobody" )._result.hasError( OnlineError::kNotFound ) );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Invite, kOfficer, kInvalidAccountID, "" )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Invite, kOfficer, kInvalidAccountID, "officer" )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Invite, kMember, kInvalidAccountID, "outside" )._result == SocialResult::NotAllowed );
    SW_EXPECT_EQUAL( 0, fixture._database.countRecords( GuildLogic::getInviteTable().getName() ) );

    SW_EXPECT_TRUE( fixture.run( GuildOperation::Invite, kOfficer, kInvalidAccountID, "outside" )._result == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Accept, kOutside, kInvalidAccountID, "", guildID )._result == SocialResult::Ok );

    SW_EXPECT_TRUE( fixture.run( GuildOperation::Leave, kOutside )._result == SocialResult::Ok );
    putBlock( fixture._database, kOutside, kOfficer );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Invite, kOfficer, kInvalidAccountID, "outside" )._result == SocialResult::Ok );
    SW_EXPECT_EQUAL( 0, fixture._database.countRecords( GuildLogic::getInviteTable().getName() ) );
}

/** @brief [GuildLogicTest] 모집 · 공지 · 꺼내기의 최소 역할은 운영 값을 따른다. 활동 응답의 표시도 같다 */
SW_TEST_CASE( GuildLogicTest, RoleThresholdsFollowThePolicy )
{
    for ( const GuildRole minRole : { GuildRole::Master, GuildRole::Member } )
    {
        GuildSettings policy        = test::SocialTestPolicy::makeGuild();
        policy._minRecruitRole      = minRole;
        policy._minAnnouncementRole = minRole;
        policy._minStorageRole      = minRole;
        GuildFixture fixture{ getAllTransferablePolicy(), policy };
        (void)fixture.makeGuild();
        fixture.grant( kMember, 10 );
        SW_REQUIRE_TRUE( fixture.transfer( GuildOperation::Deposit, kMember, 10, "test/role.dep" )._result == SocialResult::Ok );

        const bool         bAllowed = minRole == GuildRole::Member;
        const SocialResult expected = bAllowed ? SocialResult::Ok : SocialResult::NotAllowed;
        const AccountID    caller   = bAllowed ? kMember : kOfficer;
        SW_EXPECT_TRUE( fixture.run( GuildOperation::Invite, caller, kOutside )._result == expected );
        SW_EXPECT_TRUE( fixture.run( GuildOperation::SetAnnouncement, caller, kInvalidAccountID, "hi" )._result == expected );
        SW_EXPECT_TRUE( fixture.setOpen( caller, true ) == expected );
        SW_EXPECT_TRUE( fixture.run( GuildOperation::ListApplications, caller )._result == expected );
        SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Withdraw, caller, 1, "test/role.wd" )._result == expected );
        const GuildActivityInfo activity = fixture.act( GuildOperation::ViewActivity, caller )._activity;
        SW_EXPECT_TRUE( activity._bMayRecruit == ( bAllowed ? SW_TRUE : SW_FALSE ) );
        SW_EXPECT_TRUE( activity._bMayAnnounce == ( bAllowed ? SW_TRUE : SW_FALSE ) );
    }
}

/** @brief [GuildLogicTest] 정원: 100 명이면 초대받은 사람도 들어오지 못한다(GuildFull). 한 명이 나가면 들어온다 */
SW_TEST_CASE( GuildLogicTest, GuildCapacityIsEnforced )
{
    GuildFixture    fixture;
    const uint64    guildID = fixture.run( GuildOperation::Create, kMaster, kInvalidAccountID, "Full" )._info._guildID;
    const AccountID nLast   = static_cast<AccountID>( GuildLimit::kMaxMember ) + 10;
    for ( AccountID accountID = 11; accountID <= nLast; ++accountID )
    {
        SW_REQUIRE_TRUE( fixture.run( GuildOperation::Invite, kMaster, accountID )._result == SocialResult::Ok );
    }
    for ( AccountID accountID = 11; accountID < nLast; ++accountID ) // 길드장 + 99 명
    {
        SW_REQUIRE_TRUE( fixture.run( GuildOperation::Accept, accountID, kInvalidAccountID, "", guildID )._result == SocialResult::Ok );
    }
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Accept, nLast, kInvalidAccountID, "", guildID )._result == SocialResult::GuildFull );
    const GuildCompletion full = fixture.run( GuildOperation::Get, kMaster );
    SW_EXPECT_EQUAL( GuildLimit::kMaxMember, full._info._memberCount );
    SW_EXPECT_EQUAL( static_cast<size_t>( GuildLimit::kMaxMember ), full._info._listMember.size() );

    SW_EXPECT_TRUE( fixture.run( GuildOperation::Leave, 11 )._result == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Accept, nLast, kInvalidAccountID, "", guildID )._result == SocialResult::Ok );
}

/** @brief [GuildLogicTest] 떠나기: 멤버는 그냥 떠나고, 길드장은 혼자일 때만 떠나며 그러면 길드가 사라지고 이름이 풀린다. 해산 뒤 남은 초대는 NotFound 다 */
SW_TEST_CASE( GuildLogicTest, LeaveAndDissolve )
{
    GuildFixture fixture;
    const uint64 guildID = fixture.makeGuild();

    SW_EXPECT_TRUE( fixture.run( GuildOperation::Invite, kOfficer, kOutside )._result == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Leave, kMaster )._result == SocialResult::NotAllowed );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Leave, kOutside )._result == SocialResult::NotInGuild );

    fixture.clearSignals();
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Leave, kMember )._result == SocialResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._sink._listEvent.size() );
    SW_EXPECT_TRUE( fixture._sink._listEvent[0]._type == GuildLogic::Event::Type::Left );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Get, kMember )._result == SocialResult::NotInGuild );
    SW_EXPECT_EQUAL( 2, fixture.run( GuildOperation::Get, kMaster )._info._memberCount );

    SW_EXPECT_TRUE( fixture.run( GuildOperation::Leave, kOfficer )._result == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Leave, kMaster )._result == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Get, kMaster )._result == SocialResult::NotInGuild );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Accept, kOutside, kInvalidAccountID, "", guildID )._result.hasError( OnlineError::kNotFound ) );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Create, kMember, kInvalidAccountID, "Guild" )._result == SocialResult::Ok ); // 이름이 풀렸다
}

/** @brief [GuildLogicTest] 내보내기: 더 높은 역할만 할 수 있고, 내보내진 사람은 알림을 받고 길드가 없어져 다른 길드를 만들 수 있다 */
SW_TEST_CASE( GuildLogicTest, KickFollowsRoleOrder )
{
    GuildFixture fixture;
    (void)fixture.makeGuild();

    SW_EXPECT_TRUE( fixture.run( GuildOperation::Kick, kMember, kOfficer )._result == SocialResult::NotAllowed );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Kick, kOfficer, kMaster )._result == SocialResult::NotAllowed );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Kick, kMaster, kMaster )._result.hasError( OnlineError::kNotFound ) );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Kick, kMaster, kOutside )._result.hasError( OnlineError::kNotFound ) );

    fixture.clearSignals();
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Kick, kOfficer, kMember )._result == SocialResult::Ok );
    vector<SocialNotification> listNotification;
    fixture._service.pollNotifications( listNotification );
    bool bKickedNotified = false;
    for ( const SocialNotification& notification : listNotification )
    {
        if ( notification._recipientID == kMember && notification._type == SocialNotificationType::GuildChanged )
            bKickedNotified = true;
    }
    SW_EXPECT_TRUE( bKickedNotified );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._sink._listEvent.size() );
    SW_EXPECT_EQUAL( kMember, fixture._sink._listEvent[0]._accountID );
    SW_EXPECT_TRUE( fixture._sink._listEvent[0]._type == GuildLogic::Event::Type::Left );
    SW_EXPECT_EQUAL( 2, fixture.run( GuildOperation::Get, kMaster )._info._memberCount );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Create, kMember, kInvalidAccountID, "Fresh" )._result == SocialResult::Ok );
}

/** @brief [GuildLogicTest] 역할: 길드장만 바꾼다. 길드장을 넘기면 나는 임원이 되고 길드의 길드장이 바뀐다. 범위 밖 역할은 Invalid 이고 레코드를 망가뜨리지 않는다 */
SW_TEST_CASE( GuildLogicTest, RoleChangesAndMasterTransfer )
{
    GuildFixture fixture;
    (void)fixture.makeGuild();

    SW_EXPECT_TRUE( fixture.setRole( kOfficer, kMember, GuildRole::Officer ) == SocialResult::NotAllowed );
    SW_EXPECT_TRUE( fixture.setRole( kMaster, kMaster, GuildRole::Member ).hasError( OnlineError::kNotFound ) );
    SW_EXPECT_TRUE( fixture.setRole( kMaster, kMember, GuildRole::Count ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.setRole( kMaster, kMember, static_cast<GuildRole>( 200 ) ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Get, kMember )._result == SocialResult::Ok ); // 레코드가 그대로 읽힌다

    SW_EXPECT_TRUE( fixture.setRole( kMaster, kMember, GuildRole::Master ) == SocialResult::Ok );
    const GuildCompletion got = fixture.run( GuildOperation::Get, kMember );
    SW_EXPECT_EQUAL( kMember, got._info._masterID );
    for ( const GuildMember& member : got._info._listMember )
    {
        if ( member._accountID == kMember )
            SW_EXPECT_TRUE( member._role == GuildRole::Master );
        if ( member._accountID == kMaster )
            SW_EXPECT_TRUE( member._role == GuildRole::Officer );
    }
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Leave, kMaster )._result == SocialResult::Ok ); // 넘긴 사람은 이제 떠날 수 있다
}

/** @brief [GuildLogicTest] 공지: 임원 이상이 바꾸고 멤버가 읽는다. 상한을 넘으면 저장하지 않는다(깨진 UTF-8 은 요청 코덱이 막는다) */
SW_TEST_CASE( GuildLogicTest, AnnouncementIsValidatedAndShared )
{
    GuildFixture fixture;
    (void)fixture.makeGuild();
    SW_EXPECT_TRUE( fixture.run( GuildOperation::SetAnnouncement, kMember, kInvalidAccountID, "hi" )._result == SocialResult::NotAllowed );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::SetAnnouncement, kOfficer, kInvalidAccountID, "hello\nworld" )._result == SocialResult::Ok );
    SW_EXPECT_EQUAL( string( "hello\nworld" ), fixture.run( GuildOperation::Get, kMember )._info._announcement );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::SetAnnouncement, kOfficer, kInvalidAccountID, string( static_cast<size_t>( GuildLimit::kMaxAnnouncementSize ) + 1, 'x' ) )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_EQUAL( string( "hello\nworld" ), fixture.run( GuildOperation::Get, kMember )._info._announcement );
}

/** @brief [GuildLogicTest] 창고: 맡기기는 누구나, 꺼내기는 임원 이상. 잔액이 모자라면 kInsufficientFunds, 분개 키가 없으면 Invalid, 같은 키로 다시 와도 한 번만 움직인다 */
SW_TEST_CASE( GuildLogicTest, StorageMovesFundsOnce )
{
    GuildFixture fixture;
    (void)fixture.makeGuild();
    fixture.grant( kMember, 100 );

    const GuildCompletion deposited = fixture.transfer( GuildOperation::Deposit, kMember, 60, "test/dep.1" );
    SW_EXPECT_TRUE( deposited._result == SocialResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), deposited._listStorage.size() );
    SW_EXPECT_EQUAL( int64( 60 ), deposited._listStorage[0]._amount );
    SW_EXPECT_EQUAL( int64( 40 ), fixture.getBalanceOf( kMember ) );
    SW_EXPECT_TRUE( fixture.isOnlyBalanceChange( deposited, kMember ) ); // 서비스가 이 목록을 경제 키트의 잔액 변경 알림으로 보낸다

    const GuildCompletion replayed = fixture.transfer( GuildOperation::Deposit, kMember, 60, "test/dep.1" );
    SW_EXPECT_TRUE( replayed._result == SocialResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), replayed._listStorage.size() );
    SW_EXPECT_EQUAL( int64( 60 ), replayed._listStorage[0]._amount );
    SW_EXPECT_TRUE( replayed._listBalanceChange.empty() ); // 다시 온 요청의 잔액은 그때 값이라 알리지 않는다
    SW_EXPECT_EQUAL( int64( 40 ), fixture.getBalanceOf( kMember ) );

    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Deposit, kMember, 61, "test/dep.1" )._result.hasError( OnlineError::kInvalidRequest ) ); // 같은 키에 다른 내용
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Deposit, kMember, 41, "test/dep.2" )._result.hasError( OnlineError::kInsufficientFunds ) );
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Deposit, kMember, 1, "" )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Deposit, kMember, 0, "test/dep.3" )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Deposit, kOutside, 1, "test/dep.4" )._result == SocialResult::NotInGuild );

    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Withdraw, kMember, 1, "test/wd.1" )._result == SocialResult::NotAllowed );
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Withdraw, kOfficer, 61, "test/wd.2" )._result.hasError( OnlineError::kInsufficientFunds ) );
    const GuildCompletion withdrawn = fixture.transfer( GuildOperation::Withdraw, kOfficer, 10, "test/wd.3" );
    SW_REQUIRE_EQUAL( size_t( 1 ), withdrawn._listStorage.size() );
    SW_EXPECT_EQUAL( int64( 50 ), withdrawn._listStorage[0]._amount );
    SW_EXPECT_EQUAL( int64( 10 ), fixture.getBalanceOf( kOfficer ) );
    SW_EXPECT_TRUE( fixture.isOnlyBalanceChange( withdrawn, kOfficer ) );

    const GuildCompletion listed = fixture.listStorage( kMember );
    SW_REQUIRE_EQUAL( size_t( 1 ), listed._listStorage.size() );
    SW_EXPECT_TRUE( listed._listBalanceChange.empty() );
    SW_EXPECT_EQUAL( string( "cur.gold" ), listed._listStorage[0]._assetID.getText() );
    SW_EXPECT_EQUAL( int64( 50 ), listed._listStorage[0]._amount );
}

/** @brief [GuildLogicTest] 창고에 남은 것이 있으면 해산할 수 없고, 다 꺼내면 해산된다 — 재화가 사라지지 않는다 */
SW_TEST_CASE( GuildLogicTest, StorageBlocksDissolution )
{
    GuildFixture fixture;
    (void)fixture.run( GuildOperation::Create, kMaster, kInvalidAccountID, "Solo" );
    fixture.grant( kMaster, 10 );
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Deposit, kMaster, 10, "test/dep.1" )._result == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Leave, kMaster )._result == SocialResult::StorageNotEmpty );
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Withdraw, kMaster, 10, "test/wd.1" )._result == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Leave, kMaster )._result == SocialResult::Ok );
    SW_EXPECT_EQUAL( int64( 10 ), fixture.getBalanceOf( kMaster ) );
}

/** @brief [GuildLogicTest] 신청: 닫힌 길드는 GuildClosed, 길드가 있으면 AlreadyInGuild. 임원 이상이 목록을 보고 받아들이거나 지운다. 받으면 멤버가 되고 신청은 사라진다 */
SW_TEST_CASE( GuildLogicTest, ApplicationsFlow )
{
    GuildFixture        fixture;
    const uint64        guildID = fixture.makeGuild();
    constexpr AccountID kOther  = 5;

    SW_EXPECT_TRUE( fixture.run( GuildOperation::Apply, kOutside, kInvalidAccountID, "", guildID )._result == SocialResult::GuildClosed );
    SW_EXPECT_TRUE( fixture.setOpen( kMember, true ) == SocialResult::NotAllowed );
    SW_EXPECT_TRUE( fixture.setOpen( kOfficer, true ) == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Get, kMember )._info._bOpenToApply == SW_TRUE );

    SW_EXPECT_TRUE( fixture.run( GuildOperation::Apply, kOutside, kInvalidAccountID, "", 999 )._result.hasError( OnlineError::kNotFound ) );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Apply, kMember, kInvalidAccountID, "", guildID )._result == SocialResult::AlreadyInGuild );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Apply, kOutside, kInvalidAccountID, "", guildID )._result == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Apply, kOther, kInvalidAccountID, "", guildID )._result == SocialResult::Ok );

    SW_EXPECT_TRUE( fixture.run( GuildOperation::ListApplications, kMember )._result == SocialResult::NotAllowed );
    const GuildCompletion listed = fixture.run( GuildOperation::ListApplications, kOfficer );
    SW_REQUIRE_EQUAL( size_t( 2 ), listed._listApplication.size() );
    SW_EXPECT_EQUAL( kNow.count(), listed._listApplication[0]._applied.count() );

    SW_EXPECT_TRUE( fixture.run( GuildOperation::Approve, kMember, kOutside )._result == SocialResult::NotAllowed );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Approve, kOfficer, 77 )._result.hasError( OnlineError::kNotFound ) );
    fixture.clearSignals();
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Approve, kOfficer, kOutside )._result == SocialResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._sink._listEvent.size() );
    SW_EXPECT_EQUAL( kOutside, fixture._sink._listEvent[0]._accountID );
    SW_EXPECT_EQUAL( 4, fixture.run( GuildOperation::Get, kOutside )._info._memberCount );

    SW_EXPECT_TRUE( fixture.run( GuildOperation::Reject, kOfficer, kOther )._result == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Get, kOther )._result == SocialResult::NotInGuild );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::ListApplications, kOfficer )._listApplication.empty() );
}

/** @brief [GuildLogicTest] 신청 만료와 상한: 죽은 신청은 받아들이지 못하고 목록에서 빠지며, 살아 있는 신청이 50 개면 PendingLimit, 죽으면 새 신청이 자리를 얻는다. 그사이 다른 길드에 든 사람은 받을 수 없다 */
SW_TEST_CASE( GuildLogicTest, ApplicationsExpireAndAreCapped )
{
    GuildFixture fixture;
    const uint64 guildID = fixture.makeGuild();
    SW_EXPECT_TRUE( fixture.setOpen( kMaster, true ) == SocialResult::Ok );

    constexpr AccountID kFirstApplicant = 100;
    const AccountID     applicantCount  = static_cast<AccountID>( GuildLimit::kMaxApplication );
    for ( AccountID offset = 0; offset < applicantCount; ++offset )
    {
        SW_REQUIRE_TRUE( fixture.run( GuildOperation::Apply, kFirstApplicant + offset, kInvalidAccountID, "", guildID )._result == SocialResult::Ok );
    }
    constexpr AccountID kLate = 900;
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Apply, kLate, kInvalidAccountID, "", guildID )._result == SocialResult::PendingLimit );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Apply, kFirstApplicant, kInvalidAccountID, "", guildID )._result == SocialResult::Ok ); // 다시 내면 자리를 더 쓰지 않는다

    // 그사이 다른 길드에 들어간 사람
    constexpr AccountID kElsewhere = kFirstApplicant + 1;
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Create, kElsewhere, kInvalidAccountID, "Elsewhere" )._result == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Approve, kOfficer, kElsewhere )._result == SocialResult::AlreadyInGuild );

    const UnixMilliseconds deadAt = kNow + test::SocialTestPolicy::kWeek;
    GuildCompletion        dead;
    GuildRequest           requests;
    requests._operation = GuildOperation::ListApplications;
    requests._accountID = kOfficer;
    requests._now       = deadAt;
    dead                = fixture.runRequest( requests );
    SW_EXPECT_TRUE( dead._listApplication.empty() );

    GuildRequest approveRequest = requests;
    approveRequest._operation   = GuildOperation::Approve;
    approveRequest._targetID    = kFirstApplicant;
    SW_EXPECT_TRUE( fixture.runRequest( approveRequest )._result == SocialResult::InviteExpired );

    SW_EXPECT_TRUE( fixture.run( GuildOperation::Apply, kLate, kInvalidAccountID, "", guildID, deadAt )._result == SocialResult::Ok );
    requests._now = deadAt;
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.runRequest( requests )._listApplication.size() );
}

/** @brief [GuildLogicTest] 경험치와 레벨: 서버 시스템이 늘리고 레벨은 표로 응답 때 정한다 — 표를 바꾸면 저장값 그대로 레벨이 따라간다. 상한에서 멈추고, 틀린 표는 받지 않는다 */
SW_TEST_CASE( GuildLogicTest, ExperienceDrivesLevels )
{
    GuildFixture         fixture;
    const uint64         guildID = fixture.makeGuild();
    const expected<void> equal   = fixture._service.setLevelTable( vector<int64>{ 10, 10 } );
    SW_REQUIRE_FALSE( equal.has_value() );
    SW_EXPECT_FALSE( equal.error().detail().empty() );
    SW_EXPECT_FALSE( fixture._service.setLevelTable( vector<int64>{ 0 } ) );
    vector<int64> listLong;
    for ( int64 level = 1; level <= 150; ++level ) // 레벨 수는 표가 정한다(옛 상한 100)
    {
        listLong.push_back( level );
    }
    SW_REQUIRE_TRUE( fixture._service.setLevelTable( listLong ) );
    SW_EXPECT_EQUAL( 151, GuildLogicTestAccess::computeLevel( fixture._service, 150 ) );
    SW_REQUIRE_TRUE( fixture._service.setLevelTable( vector<int64>{ 10, 30 } ) );
    SW_EXPECT_EQUAL( 1, GuildLogicTestAccess::computeLevel( fixture._service, 9 ) );
    SW_EXPECT_EQUAL( 2, GuildLogicTestAccess::computeLevel( fixture._service, 10 ) );
    SW_EXPECT_EQUAL( 3, GuildLogicTestAccess::computeLevel( fixture._service, 1000 ) );

    fixture.clearSignals();
    fixture._service.addExperience( guildID, 15, kNow );
    SW_EXPECT_EQUAL( 1, fixture._store.pollCompletions() );
    vector<SocialNotification> listNotification;
    fixture._service.pollNotifications( listNotification );
    SW_EXPECT_EQUAL( size_t( 3 ), listNotification.size() ); // 멤버 모두
    vector<GuildCompletion> listCompletion;
    fixture._service.takeCompletions( listCompletion );
    SW_EXPECT_TRUE( listCompletion.empty() );

    const GuildCompletion got = fixture.run( GuildOperation::Get, kMember );
    SW_EXPECT_EQUAL( int64( 15 ), got._info._experience );
    SW_EXPECT_EQUAL( 2, got._info._level );
    SW_REQUIRE_TRUE( fixture._service.setLevelTable( vector<int64>{ 5, 7, 9 } ) );
    SW_EXPECT_EQUAL( 4, fixture.run( GuildOperation::Get, kMember )._info._level );

    fixture._service.addExperience( guildID, 1ll << 60, kNow );
    fixture._service.addExperience( guildID, 1ll << 60, kNow ); // 두 번 넘겨도 넘치지 않는다
    fixture._service.addExperience( guildID, 0, kNow );         // 무시된다
    fixture._service.addExperience( 999, 5, kNow );             // 없는 길드
    while ( fixture._store.pollCompletions() > 0 )
    {
    }
    SW_EXPECT_EQUAL( int64( 1 ) << 53, fixture.run( GuildOperation::Get, kMember )._info._experience );
    SW_EXPECT_EQUAL( 0, fixture._service.getPendingCount() );
}

/** @brief [GuildLogicTest] 로그인한 계정의 길드를 찾으면 MemberAttached 이벤트가 나고 완료는 없다. 길드가 없으면 이벤트도 없다 */
SW_TEST_CASE( GuildLogicTest, AttachRaisesEventOnly )
{
    GuildFixture fixture;
    const uint64 guildID = fixture.makeGuild();
    fixture._service.attachAccount( kMember, kNow );
    fixture._service.attachAccount( kOutside, kNow );
    while ( fixture._store.pollCompletions() > 0 )
    {
    }
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._sink._listEvent.size() );
    SW_EXPECT_TRUE( fixture._sink._listEvent[0]._type == GuildLogic::Event::Type::MemberAttached );
    SW_EXPECT_EQUAL( kMember, fixture._sink._listEvent[0]._accountID );
    SW_EXPECT_EQUAL( guildID, fixture._sink._listEvent[0]._guildID );
    vector<GuildCompletion> listCompletion;
    fixture._service.takeCompletions( listCompletion );
    SW_EXPECT_TRUE( listCompletion.empty() );
}

/** @brief [GuildLogicTest] 저장소 실패: Unavailable 이고 데이터 · 알림 · 이벤트가 그대로다. 다시 하면 된다. 읽기 실패도 NotInGuild 로 속이지 않는다 */
SW_TEST_CASE( GuildLogicTest, StoreFailuresChangeNothing )
{
    GuildFixture fixture;
    (void)fixture.makeGuild();
    const uint64 hashBefore = MemoryServiceDatabaseTestAccess::computeContentHash( fixture._database );

    MemoryServiceDatabaseTestAccess::armFault( fixture._database, ServiceStoreFault::RejectCommit );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Leave, kMember )._result.hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_EQUAL( hashBefore, MemoryServiceDatabaseTestAccess::computeContentHash( fixture._database ) );
    SW_EXPECT_TRUE( fixture._sink._listEvent.empty() );
    vector<SocialNotification> listNotification;
    fixture._service.pollNotifications( listNotification );
    SW_EXPECT_TRUE( listNotification.empty() );

    MemoryServiceDatabaseTestAccess::armFault( fixture._database, ServiceStoreFault::RejectRead );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Get, kMember )._result.hasError( OnlineError::kUnavailable ) );

    SW_EXPECT_TRUE( fixture.run( GuildOperation::Leave, kMember )._result == SocialResult::Ok );
}

/**
 * @brief [GuildLogicTest] 이전 불가 자산(유료 재화)은 맡긴 사람별 몫에 든다 — 다른 임원은 맡긴 사람이 준 허용의 한도 안에서만 꺼내고, 허용을 거두면 못 꺼낸다.
 *        맡긴 본인은 언제나 꺼낸다. 이전 가능 자산은 그대로 공용 창고이다(감사 O-10, 사용자 결정: 맡긴 당사자가 허용한 권한 안에서만)
 */
SW_TEST_CASE( GuildLogicTest, NonTransferableShareNeedsDepositorGrant )
{
    PaidGemPolicy policy;
    GuildFixture  fixture{ policy };
    (void)fixture.makeGuild();
    fixture.grant( kMember, 100, "cur.gem" );
    fixture.grant( kMember, 100 );

    const GuildCompletion deposited = fixture.transfer( GuildOperation::Deposit, kMember, 30, "test/gem.dep", "cur.gem" );
    SW_EXPECT_TRUE( deposited._result == SocialResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), deposited._listStorage.size() );
    SW_EXPECT_EQUAL( int64( 30 ), deposited._listStorage[0]._amount );
    SW_EXPECT_EQUAL( kMember, deposited._listStorage[0]._depositorID );
    SW_EXPECT_EQUAL( int64( 70 ), fixture.getBalanceOf( kMember, "cur.gem" ) );
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Deposit, kMember, 1, "test/gem.dep2", "cur.gem", kMember )._result.hasError( OnlineError::kInvalidRequest ) ); // 몫 주인은 서버가 정한다

    // 허용이 없으면 임원도 못 꺼내고, 몫을 적지 않으면 규칙 밖이다
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Withdraw, kOfficer, 5, "test/gem.wd1", "cur.gem", kMember )._result == SocialResult::NotAllowed );
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Withdraw, kOfficer, 5, "test/gem.wd2", "cur.gem" )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Withdraw, kMaster, 5, "test/gem.wd3", "cur.gem", kMember )._result == SocialResult::NotAllowed );

    // 허용의 규칙: 맡긴 사람이 지금 멤버에게만, 이전 불가 자산에만, 자기 자신은 아니다
    SW_EXPECT_TRUE( fixture.setGrant( GuildOperation::GrantWithdrawal, kMember, kOutside, 10, 101 ).hasError( OnlineError::kNotFound ) );
    SW_EXPECT_TRUE( fixture.setGrant( GuildOperation::GrantWithdrawal, kMember, kOfficer, 10, 102, "cur.gold" ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.setGrant( GuildOperation::GrantWithdrawal, kMember, kMember, 10, 103 ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.setGrant( GuildOperation::GrantWithdrawal, kMember, kOfficer, 10, 0 ).hasError( OnlineError::kInvalidRequest ) );

    // 한도 10 안에서 꺼낸다. 다시 온 같은 부여는 쓴 만큼 줄어든 한도를 되돌리지 않는다
    SW_EXPECT_TRUE( fixture.setGrant( GuildOperation::GrantWithdrawal, kMember, kOfficer, 10, 1 ) == SocialResult::Ok );
    const GuildCompletion withdrawn = fixture.transfer( GuildOperation::Withdraw, kOfficer, 6, "test/gem.wd4", "cur.gem", kMember );
    SW_EXPECT_TRUE( withdrawn._result == SocialResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), withdrawn._listStorage.size() );
    SW_EXPECT_EQUAL( int64( 24 ), withdrawn._listStorage[0]._amount );
    SW_EXPECT_EQUAL( kMember, withdrawn._listStorage[0]._depositorID );
    SW_EXPECT_EQUAL( int64( 6 ), fixture.getBalanceOf( kOfficer, "cur.gem" ) );
    SW_EXPECT_TRUE( fixture.setGrant( GuildOperation::GrantWithdrawal, kMember, kOfficer, 10, 1 ) == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Withdraw, kOfficer, 5, "test/gem.wd5", "cur.gem", kMember )._result == SocialResult::NotAllowed ); // 남은 한도 4
    const GuildCompletion ownGrants = fixture.listStorage( kMember );                                                                                    // 준 사람의 목록에만 남은 한도가 실린다
    SW_REQUIRE_EQUAL( size_t( 1 ), ownGrants._listGrant.size() );
    SW_EXPECT_EQUAL( kOfficer, ownGrants._listGrant[0]._otherID );
    SW_EXPECT_EQUAL( int64( 4 ), ownGrants._listGrant[0]._remaining );
    SW_EXPECT_TRUE( fixture.listStorage( kOfficer )._listGrant.empty() );
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Withdraw, kOfficer, 4, "test/gem.wd6", "cur.gem", kMember )._result == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Withdraw, kOfficer, 4, "test/gem.wd6", "cur.gem", kMember )._result == SocialResult::Ok ); // 한도를 다 쓴 뒤 다시 온 같은 요청
    SW_EXPECT_EQUAL( int64( 10 ), fixture.getBalanceOf( kOfficer, "cur.gem" ) );

    // 새 허용을 거두면 다시 못 꺼낸다. 다시 온 회수도 Ok 이다
    SW_EXPECT_TRUE( fixture.setGrant( GuildOperation::GrantWithdrawal, kMember, kOfficer, 10, 2 ) == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.setGrant( GuildOperation::RevokeWithdrawal, kOfficer, kMember, 0, 10 ) == SocialResult::Ok ); // 남이 준 허용은 거둘 수 없다 — 키의 맡긴 사람이 요청한 계정이라 지울 것이 없다
    SW_EXPECT_TRUE( fixture.setGrant( GuildOperation::RevokeWithdrawal, kMember, kOfficer, 0, 11 ) == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.setGrant( GuildOperation::RevokeWithdrawal, kMember, kOfficer, 0, 11 ) == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Withdraw, kOfficer, 1, "test/gem.wd7", "cur.gem", kMember )._result == SocialResult::NotAllowed );

    // 맡긴 본인은 허용 없이 꺼낸다(멤버 역할이어도)
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Withdraw, kMember, 5, "test/gem.wd8", "cur.gem", kMember )._result == SocialResult::Ok );
    SW_EXPECT_EQUAL( int64( 75 ), fixture.getBalanceOf( kMember, "cur.gem" ) );

    // 이전 가능 자산은 공용 창고 — 몫 주인이 없고 임원이 꺼낸다
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Deposit, kMember, 10, "test/gold.dep" )._result == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Withdraw, kOfficer, 1, "test/gold.wd", "cur.gold", kMember )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Withdraw, kOfficer, 1, "test/gold.wd" )._result == SocialResult::Ok );

    const GuildCompletion listed = fixture.listStorage( kOfficer );
    SW_REQUIRE_EQUAL( size_t( 2 ), listed._listStorage.size() );
    SW_EXPECT_EQUAL( string( "cur.gold" ), listed._listStorage[0]._assetID.getText() );
    SW_EXPECT_EQUAL( int64( 9 ), listed._listStorage[0]._amount );
    SW_EXPECT_EQUAL( kInvalidAccountID, listed._listStorage[0]._depositorID );
    SW_EXPECT_EQUAL( string( "cur.gem" ), listed._listStorage[1]._assetID.getText() );
    SW_EXPECT_EQUAL( int64( 15 ), listed._listStorage[1]._amount );
    SW_EXPECT_EQUAL( kMember, listed._listStorage[1]._depositorID );
}

/** @brief [GuildLogicTest] 정책이 이전 불가로 답한 자산은 공용 창고에 들지 않는다 — 허용 없는 임원은 몫을 적든 안 적든 꺼내지 못하고 잔액도 그대로다 */
SW_TEST_CASE( GuildLogicTest, PolicyRefusedAssetDoesNotMoveToAnotherAccount )
{
    DenyAllTransferPolicy policy;
    GuildFixture          fixture{ policy };
    (void)fixture.makeGuild();
    fixture.grant( kMember, 50 );
    const GuildCompletion deposited = fixture.transfer( GuildOperation::Deposit, kMember, 20, "test/deny.dep" );
    SW_EXPECT_TRUE( deposited._result == SocialResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), deposited._listStorage.size() );
    SW_EXPECT_EQUAL( kMember, deposited._listStorage[0]._depositorID );
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Withdraw, kOfficer, 5, "test/deny.wd1" )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Withdraw, kOfficer, 5, "test/deny.wd2", "cur.gold", kMember )._result == SocialResult::NotAllowed );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kOfficer, "cur.gold" ) );
}

/** @brief [GuildLogicTest] 친구 키트는 원장 정책(경제 키트)을 필수로 받는다 — 경제 키트 없는 설정은 기동 오류다. 정책 없이 서면 모든 자산이 이전 가능으로 보인다 */
SW_TEST_CASE( GuildLogicTest, SocialKitWithoutEconomyKitStopsStartup )
{
    constexpr const utf8*      kServerJSON = R"({ "_mapStore": { "local": { "_driver": "memory" } }, "_mapCache": { "local": { "_driver": "memory" } } })";
    test::OnlineRuntimeFixture fixture;
    const expected<void>       failed = fixture.fromConfig( test::OnlineRuntimeFixture::withServerBaseSettings( kServerJSON ),
                                                            test::OnlineRuntimeFixture::withBaseSettings( R"({ "_storeName": "local", "_cacheName": "local", "_mapKit": { "social": {} } })" ), kNow );
    SW_REQUIRE_FALSE( failed.has_value() );
    StringBuilder<constant::buffer::kMax512> errorBuilder;
    errorBuilder.appendFormat( "%#", failed.error() );
    SW_EXPECT_TRUE( errorBuilder.toString().find( "needs economy" ) != string::npos );
}

/** @brief [GuildLogicTest] 맡긴 몫이 남은 길드는 해산하지 못하고, 몫의 주인이 꺼내면 해산된다 — 공용 창고만 보던 해산 확인이 맡긴 사람별 몫까지 본다 */
SW_TEST_CASE( GuildLogicTest, DepositorShareBlocksDissolution )
{
    PaidGemPolicy policy;
    GuildFixture  fixture{ policy };
    (void)fixture.run( GuildOperation::Create, kMaster, kInvalidAccountID, "Solo" );
    fixture.grant( kMaster, 10, "cur.gem" );
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Deposit, kMaster, 10, "test/gem.dep", "cur.gem" )._result == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.runKeyed( GuildOperation::Leave, kMaster, kInvalidAccountID, "test/leave.1" ) == SocialResult::StorageNotEmpty );
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Withdraw, kMaster, 10, "test/gem.wd", "cur.gem", kMaster )._result == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.runKeyed( GuildOperation::Leave, kMaster, kInvalidAccountID, "test/leave.2" ) == SocialResult::Ok );
    SW_EXPECT_EQUAL( int64( 10 ), fixture.getBalanceOf( kMaster, "cur.gem" ) );
}

/** @brief [GuildLogicTest] 맡긴 사람이 떠나거나 내보내지면 그의 몫이 같은 트랜잭션에서 그 계정으로 돌아간다 — 멤버가 아니게 된 뒤 아무도 꺼낼 수 없는 몫이 남지 않는다 */
SW_TEST_CASE( GuildLogicTest, DepositorShareReturnsOnLeaveAndKick )
{
    PaidGemPolicy policy;
    GuildFixture  fixture{ policy };
    (void)fixture.makeGuild();
    fixture.grant( kMember, 20, "cur.gem" );
    fixture.grant( kOfficer, 20, "cur.gem" );
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Deposit, kMember, 7, "test/gem.dep1", "cur.gem" )._result == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Deposit, kOfficer, 9, "test/gem.dep2", "cur.gem" )._result == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.setGrant( GuildOperation::GrantWithdrawal, kOfficer, kMaster, 5, 1 ) == SocialResult::Ok );

    SW_EXPECT_TRUE( fixture.run( GuildOperation::Leave, kMember )._result.hasError( OnlineError::kInvalidRequest ) ); // 돌려주는 이동의 분개 키가 없다
    const GuildCompletion left = fixture.completeKeyed( GuildOperation::Leave, kMember, kInvalidAccountID, "test/leave.1" );
    SW_EXPECT_TRUE( left._result == SocialResult::Ok );
    SW_EXPECT_EQUAL( int64( 20 ), fixture.getBalanceOf( kMember, "cur.gem" ) );
    SW_EXPECT_TRUE( fixture.isOnlyBalanceChange( left, kMember, "cur.gem" ) );

    const GuildCompletion kicked = fixture.completeKeyed( GuildOperation::Kick, kMaster, kOfficer, "test/kick.1" );
    SW_EXPECT_TRUE( kicked._result == SocialResult::Ok );
    SW_EXPECT_EQUAL( int64( 20 ), fixture.getBalanceOf( kOfficer, "cur.gem" ) );
    SW_EXPECT_TRUE( fixture.isOnlyBalanceChange( kicked, kOfficer, "cur.gem" ) ); // 알림은 내보낸 사람이 아니라 몫을 돌려받은 사람에게 간다
    SW_EXPECT_TRUE( fixture.listStorage( kMaster )._listStorage.empty() );
    SW_EXPECT_TRUE( fixture.runKeyed( GuildOperation::Leave, kMaster, kInvalidAccountID, "test/leave.2" ) == SocialResult::Ok ); // 남은 몫 · 허용이 없어 해산된다
}

/** @brief [GuildLogicTest] 허용을 받은 멤버가 떠나면 받은 허용이 같은 트랜잭션에서 지워진다 — 다시 들어와도 맡긴 사람이 모르는 사이 권한이 살아나지 않는다 */
SW_TEST_CASE( GuildLogicTest, ReceivedGrantEndsWithMembership )
{
    PaidGemPolicy policy;
    GuildFixture  fixture{ policy };
    const uint64  guildID = fixture.makeGuild();
    fixture.grant( kMember, 20, "cur.gem" );
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Deposit, kMember, 10, "test/gem.dep", "cur.gem" )._result == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.setGrant( GuildOperation::GrantWithdrawal, kMember, kOfficer, 5, 1 ) == SocialResult::Ok );

    SW_EXPECT_TRUE( fixture.runKeyed( GuildOperation::Leave, kOfficer, kInvalidAccountID, "test/leave.1" ) == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Invite, kMaster, kOfficer )._result == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Accept, kOfficer, kInvalidAccountID, "", guildID )._result == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Withdraw, kOfficer, 1, "test/gem.wd", "cur.gem", kMember )._result == SocialResult::NotAllowed );
}

/** @brief [GuildLogicTest] 회수 뒤 늦게 다시 온 같은 부여(같은 멱등 키)는 처음 결과만 돌려주고 허용을 되살리지 않는다 — 부여 · 회수의 키는 원장 보존 기간 동안 멱등 기록에 남는다 */
SW_TEST_CASE( GuildLogicTest, LateGrantReplayAfterRevokeChangesNothing )
{
    PaidGemPolicy policy;
    GuildFixture  fixture{ policy };
    (void)fixture.makeGuild();
    fixture.grant( kMember, 20, "cur.gem" );
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Deposit, kMember, 10, "test/gem.dep", "cur.gem" )._result == SocialResult::Ok );

    SW_EXPECT_TRUE( fixture.setGrant( GuildOperation::GrantWithdrawal, kMember, kOfficer, 5, 1 ) == SocialResult::Ok ); // 키 A
    SW_EXPECT_TRUE( fixture.setGrant( GuildOperation::RevokeWithdrawal, kMember, kOfficer, 0, 2 ) == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.setGrant( GuildOperation::GrantWithdrawal, kMember, kOfficer, 5, 1 ) == SocialResult::Ok ); // 키 A 재전송
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Withdraw, kOfficer, 1, "test/gem.wd", "cur.gem", kMember )._result == SocialResult::NotAllowed );
}

/**
 * @brief [GuildLogicTest] 길드를 떠난 계정을 지워도 그가 낸 허용 부여의 멱등 기록(키에 계정 id)과 그 색인 줄이 지워진다 — 길드가 없는 계정도 지난 기록이 있다
 * @details 변이: 지우기를 멤버십 읽기(길드 없으면 바로 Ok) 뒤에 두면 기록이 남아 진다.
 */
SW_TEST_CASE( GuildLogicTest, AccountDeletionErasesGrantIdempotencyWithoutGuild )
{
    PaidGemPolicy policy;
    GuildFixture  fixture{ policy };
    (void)fixture.makeGuild();
    SW_REQUIRE_TRUE( fixture.setGrant( GuildOperation::GrantWithdrawal, kMember, kOfficer, 5, 1 ) == SocialResult::Ok );
    SW_REQUIRE_TRUE( fixture.runKeyed( GuildOperation::Leave, kMember, kInvalidAccountID, "test/leave.1" ) == SocialResult::Ok );
    SW_REQUIRE_EQUAL( 1, fixture._database.countRecords( ServiceIdempotencyTestAccess::getTable().getName() ) );

    SW_REQUIRE_TRUE( GuildLogic::deleteAccount( fixture._database, kMember, kNow ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, fixture._database.countRecords( ServiceIdempotencyTestAccess::getTable().getName() ) );
    SW_EXPECT_EQUAL( 0, fixture._database.countRecords( ServiceIdempotencyTestAccess::getExpiryTable().getName() ) );
}

/**
 * @brief [GuildLogicTest] 계정 삭제(길드장) → 길드 키트에 그 계정의 레코드 0: 멤버십 · 맡긴 몫(소각) · 준 허용이 지워지고 길드장은 임원에게 넘어간다(감사 P0-7)
 * @details 변이: 길드장 넘기기를 빼면 길드에 길드장이 없고, 몫 소각을 빼면 맡김 잔액이 남아 진다.
 */
SW_TEST_CASE( GuildLogicTest, AccountDeletionHandsOverTheGuild )
{
    PaidGemPolicy policy;
    GuildFixture  fixture{ policy };
    const uint64  guildID = fixture.makeGuild();
    fixture.grant( kMaster, 100, "cur.gem" );
    SW_REQUIRE_TRUE( fixture.transfer( GuildOperation::Deposit, kMaster, 30, "test/gem.master", "cur.gem" )._result == SocialResult::Ok );
    SW_REQUIRE_TRUE( fixture.setGrant( GuildOperation::GrantWithdrawal, kMaster, kOfficer, 10, 201 ) == SocialResult::Ok );

    SW_REQUIRE_TRUE( GuildLogic::deleteAccount( fixture._database, kMaster, kNow ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, countAccountField( fixture._database, GuildLogic::getAccountGuildTable(), kMaster, 0 ) );
    SW_EXPECT_EQUAL( 0, countAccountField( fixture._database, GuildLogic::getMemberTable(), kMaster, 1 ) );
    SW_EXPECT_EQUAL( 0, countAccountField( fixture._database, GuildLogic::getDepositorTable(), kMaster, 1 ) );
    SW_EXPECT_EQUAL( 0, countAccountField( fixture._database, GuildLogic::getGrantTable(), kMaster, 1 ) );
    vector<LedgerBalance>                   listShare;
    StringBuilder<constant::buffer::kMax64> shareToken;
    shareToken.appendFormat( "%#.%#", ServiceKeyUtil::makeHex64( guildID ), ServiceKeyUtil::makeHex64( kMaster ) );
    SW_REQUIRE_TRUE( LedgerStore::listBalances( fixture._database, LedgerHolder::makeEscrow( "guild", shareToken.view() ), listShare ) ==
                     ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( listShare.empty() ); // 돌려줄 계정이 없다 — 소각이다
    const GuildCompletion got = fixture.run( GuildOperation::Get, kOfficer );
    SW_EXPECT_EQUAL( kOfficer, got._info._masterID );
    SW_EXPECT_EQUAL( 2, got._info._memberCount );
    SW_EXPECT_TRUE( GuildLogic::deleteAccount( fixture._database, kMaster, kNow ) == ServiceStoreResult::Ok ); // 멱등
}

/** @brief [GuildLogicTest] 계정 삭제(밖의 사람) → 받은 초대와 그 만료 색인, 낸 신청과 역색인이 0 이다(감사 P0-7) */
SW_TEST_CASE( GuildLogicTest, AccountDeletionErasesInvitesAndApplications )
{
    GuildFixture fixture;
    const uint64 guildID = fixture.makeGuild();
    SW_REQUIRE_TRUE( fixture.run( GuildOperation::Invite, kMaster, kOutside )._result == SocialResult::Ok );
    SW_REQUIRE_TRUE( fixture.setOpen( kOfficer, true ) == SocialResult::Ok );
    SW_REQUIRE_TRUE( fixture.run( GuildOperation::Apply, kOutside, kInvalidAccountID, "", guildID )._result == SocialResult::Ok );

    SW_REQUIRE_TRUE( GuildLogic::deleteAccount( fixture._database, kOutside, kNow ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, countAccountField( fixture._database, GuildLogic::getInviteTable(), kOutside, 0 ) );
    SW_EXPECT_EQUAL( 0, countAccountField( fixture._database, GuildLogic::getInviteExpiryTable(), kOutside, 1 ) ); // 색인 키 `<시각>/<나>/<길드>` — 수락한 초대의 줄은 TTL 쓸기가 지운다
    SW_EXPECT_EQUAL( 0, countAccountField( fixture._database, GuildLogic::getApplicationTable(), kOutside, 1 ) );
    SW_EXPECT_EQUAL( 0, countAccountField( fixture._database, GuildLogic::getAccountApplicationTable(), kOutside, 0 ) );
}

/** @brief [GuildLogicTest] 계정 삭제(혼자 남은 길드장) → 공용 창고를 소각하고 길드를 해산한다 — 창고가 차 있으면 떠나기는 막히지만 지운 계정은 돌려받을 사람이 없다(감사 P0-7) */
SW_TEST_CASE( GuildLogicTest, AccountDeletionDissolvesASoloGuild )
{
    GuildFixture fixture;
    const uint64 guildID = fixture.run( GuildOperation::Create, kOutside, kInvalidAccountID, "Solo" )._info._guildID;
    SW_REQUIRE_TRUE( guildID != 0 );
    fixture.grant( kOutside, 100 );
    SW_REQUIRE_TRUE( fixture.transfer( GuildOperation::Deposit, kOutside, 50, "test/solo.dep" )._result == SocialResult::Ok );

    SW_REQUIRE_TRUE( GuildLogic::deleteAccount( fixture._database, kOutside, kNow ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, fixture._database.countRecords( GuildLogic::getGuildTable() ) );
    SW_EXPECT_EQUAL( 0, fixture._database.countRecords( GuildLogic::getNameTable() ) );
    SW_EXPECT_EQUAL( 0, fixture._database.countRecords( GuildLogic::getMemberTable() ) );
    SW_EXPECT_EQUAL( 0, fixture._database.countRecords( GuildLogic::getAccountGuildTable() ) );
    vector<LedgerBalance> listStorage;
    SW_REQUIRE_TRUE( LedgerStore::listBalances( fixture._database, LedgerHolder::makeEscrow( "guild", ServiceKeyUtil::makeHex64( guildID ) ), listStorage ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( listStorage.empty() );
}

/** @brief [GuildLogicTest] 역할을 읽은 뒤 커밋 전에 멤버로 내려간 임원의 공지는 들어가지 않는다 — 멤버 역할 읽기가 커밋 조건이라 다시 읽고 NotAllowed 다(감사 "다음 할 일" 5 번) */
SW_TEST_CASE( GuildLogicTest, DemotionBetweenReadAndCommitRefusesTheAnnouncement )
{
    GuildFixture fixture; // 다른 서버 — 같은 데이터베이스에 붙은 길드 서비스
    (void)fixture.makeGuild();
    InterleavingConnection connection( fixture, [&fixture]
    { SW_EXPECT_TRUE( fixture.setRole( kMaster, kOfficer, GuildRole::Member ) == SocialResult::Ok ); } );

    GuildRequest request;
    request._operation = GuildOperation::SetAnnouncement;
    request._accountID = kOfficer;
    request._text      = "officer notice";
    request._now       = kNow;
    SW_EXPECT_TRUE( runOnSecondServer( connection, request )._result == SocialResult::NotAllowed );
    SW_EXPECT_EQUAL( string(), fixture.run( GuildOperation::Get, kMember )._info._announcement );
}

/**
 * @brief [GuildLogicTest] 떠나는 임원이 허용 목록을 읽은 뒤 커밋 전에 그에게 준 허용은 떠나기와 함께 지워진다 — 읽기 집합이 허용 목록을 범위 조건으로 걸어
 *        끼어든 부여(팬텀)에 떠나기 커밋이 Conflict 로 다시 읽는다. 다시 들어와도 그 허용으로 꺼내지 못한다(감사 "다음 할 일" 5 번)
 */
SW_TEST_CASE( GuildLogicTest, GrantBetweenReadAndCommitEndsWithTheLeave )
{
    PaidGemPolicy policy;
    GuildFixture  fixture{ policy };
    const uint64  guildID = fixture.makeGuild();
    fixture.grant( kMember, 20, "cur.gem" );
    SW_REQUIRE_TRUE( fixture.transfer( GuildOperation::Deposit, kMember, 10, "test/gem.dep", "cur.gem" )._result == SocialResult::Ok );
    InterleavingConnection connection( fixture, [&fixture]
    { SW_EXPECT_TRUE( fixture.setGrant( GuildOperation::GrantWithdrawal, kMember, kOfficer, 5, 1 ) == SocialResult::Ok ); } );

    GuildRequest leave;
    leave._operation  = GuildOperation::Leave;
    leave._accountID  = kOfficer;
    leave._journalKey = "test/leave.1";
    leave._now        = kNow;
    SW_EXPECT_TRUE( runOnSecondServer( connection, leave, policy )._result == SocialResult::Ok );
    SW_EXPECT_EQUAL( 0, countAccountField( fixture._database, GuildLogic::getGrantTable(), kOfficer, 2 ) ); // 키 `<길드>/<맡긴 사람>/<받는 계정>/<자산>`
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Invite, kMaster, kOfficer )._result == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.run( GuildOperation::Accept, kOfficer, kInvalidAccountID, "", guildID )._result == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.transfer( GuildOperation::Withdraw, kOfficer, 1, "test/gem.wd", "cur.gem", kMember )._result == SocialResult::NotAllowed );
}

/** @brief [GuildLogicTest] 신청 목록을 읽은 뒤 커밋 전에 다른 신청이 마지막 자리를 채우면 이 신청은 PendingLimit 다 — 신청 목록이 범위 조건이라 다시 세어 상한을 넘지 않는다(감사 "다음 할 일" 5 번) */
SW_TEST_CASE( GuildLogicTest, ApplicationBetweenReadAndCommitKeepsTheCap )
{
    GuildFixture fixture;
    const uint64 guildID = fixture.makeGuild();
    SW_REQUIRE_TRUE( fixture.setOpen( kMaster, true ) == SocialResult::Ok );
    constexpr AccountID kFirstApplicant = 100;
    const AccountID     applicantCount  = static_cast<AccountID>( GuildLimit::kMaxApplication ) - 1;
    for ( AccountID offset = 0; offset < applicantCount; ++offset )
    {
        SW_REQUIRE_TRUE( fixture.run( GuildOperation::Apply, kFirstApplicant + offset, kInvalidAccountID, "", guildID )._result == SocialResult::Ok );
    }
    constexpr AccountID    kOtherApplicant = 900;
    InterleavingConnection connection( fixture, [&fixture, guildID]
    { SW_EXPECT_TRUE( fixture.run( GuildOperation::Apply, kOtherApplicant, kInvalidAccountID, "", guildID )._result == SocialResult::Ok ); } );

    GuildRequest apply;
    apply._operation = GuildOperation::Apply;
    apply._accountID = kOtherApplicant + 1;
    apply._guildID   = guildID;
    apply._now       = kNow;
    SW_EXPECT_TRUE( runOnSecondServer( connection, apply )._result == SocialResult::PendingLimit );
    SW_EXPECT_EQUAL( static_cast<int32>( GuildLimit::kMaxApplication ), static_cast<int32>( fixture._database.countRecords( GuildLogic::getApplicationTable() ) ) ); // 목록 응답은 상한에서 잘리므로 표를 센다
}

/**
 * @brief [GuildLogicTest] 창고 품목 300 개(공용 창고 291, 맡긴 사람 셋의 몫 9)를 커서로 쪽마다 읽으면 끝까지 빠짐 · 겹침 없이 키 순서로 오고, 마지막 쪽 뒤 커서가 빈다
 * @details 쪽 크기 7 은 보유자 경계(공용 창고 → 몫, 몫 → 몫)를 쪽 가운데에 걸치게 한다. 옛 구현은 상한 128 에서 잘라 뒤 172 개를 보이지 않았다.
 */
SW_TEST_CASE( GuildLogicTest, StoragePagesReachEveryItem )
{
    GemPrefixPolicy policy;
    GuildFixture    fixture{ policy };
    const uint64    guildID = fixture.makeGuild();

    constexpr int32 kCommonCount = 291;
    for ( int32 index = 0; index < kCommonCount; ++index )
    {
        StringBuilder<constant::buffer::kMax64> assetIDBuilder;
        assetIDBuilder.appendFormat( "item.a%03d", index );
        const string          assetID( assetIDBuilder.view() );
        LedgerTransferRequest request = LedgerTransferRequest::makeWithoutPolicy();
        request.addPosting( LedgerHolder::makeMint(), LedgerHolder::makeEscrow( "guild", ServiceKeyUtil::makeHex64( guildID ) ), LedgerAssetID::parseOrEmpty( assetID ), 1 + index );
        StringBuilder<constant::buffer::kMax64> journalKey;
        journalKey.appendFormat( "test/storage/%#", assetID );
        request._journalKey = journalKey.toString();
        request._reason     = "test.grant";
        LedgerTransferResult result;
        SW_REQUIRE_TRUE( LedgerStore::executeTransfer( fixture._database, request, result ) == LedgerResult::Ok );
    }
    for ( const AccountID depositorID : { kMaster, kOfficer, kMember } )
    {
        for ( const string_view assetID : { "gem.blue", "gem.green", "gem.red" } )
        {
            fixture.grant( depositorID, 5, assetID );
            fixed_string<constant::buffer::kMax64> journalKey;
            formatstring( journalKey, "test/share/%#/%#", depositorID, assetID );
            SW_REQUIRE_TRUE( fixture.transfer( GuildOperation::Deposit, depositorID, 5, journalKey.view(), assetID )._result == SocialResult::Ok );
        }
    }

    vector<GuildStorageItem> listAll;
    GuildStorageCursor       cursor;
    int32                    pageCount = 0;
    while ( true )
    {
        GuildCompletion page = fixture.listStorage( kMember, cursor, 7 );
        SW_REQUIRE_TRUE( page._result == SocialResult::Ok );
        SW_REQUIRE_TRUE( page._listStorage.size() <= size_t( 7 ) );
        listAll.insert( listAll.end(), page._listStorage.begin(), page._listStorage.end() );
        ++pageCount;
        SW_REQUIRE_TRUE( pageCount <= 50 ); // 커서가 나아가지 않으면 멈춘다
        if ( page._storageNextCursor.isEnd() )
            break;
        cursor = page._storageNextCursor;
    }
    SW_REQUIRE_EQUAL( size_t( 300 ), listAll.size() );
    for ( size_t index = 1; index < listAll.size(); ++index ) // 키 순서로 엄격히 늘어난다 — 겹침이 없다
    {
        const GuildStorageItem& before     = listAll[index - 1];
        const GuildStorageItem& after      = listAll[index];
        const bool              bAscending = before._depositorID < after._depositorID || ( before._depositorID == after._depositorID && before._assetID < after._assetID );
        SW_EXPECT_TRUE( bAscending );
    }
    for ( int32 index = 0; index < kCommonCount; ++index ) // 공용 창고가 먼저, 양까지 그대로
    {
        SW_EXPECT_EQUAL( kInvalidAccountID, listAll[static_cast<size_t>( index )]._depositorID );
        SW_EXPECT_EQUAL( int64( 1 + index ), listAll[static_cast<size_t>( index )]._amount );
    }
    SW_EXPECT_EQUAL( kMaster, listAll[static_cast<size_t>( kCommonCount )]._depositorID );
    SW_EXPECT_EQUAL( string( "gem.blue" ), listAll[static_cast<size_t>( kCommonCount )]._assetID.getText() );
    SW_EXPECT_EQUAL( kMember, listAll.back()._depositorID );
    SW_EXPECT_EQUAL( string( "gem.red" ), listAll.back()._assetID.getText() );
}

/**
 * @brief [GuildLogicTest] 클라이언트가 보낸 쪽 크기는 서버 상한(`kMaxStoragePage`)으로 잘리고, 1 보다 작은 크기 · 자산 id 가 아닌 커서 · 자산 없이 맡긴 사람만 든 커서는 규칙 밖이다
 */
SW_TEST_CASE( GuildLogicTest, StoragePageSizeIsCappedByTheServer )
{
    GuildFixture fixture;
    const uint64 guildID = fixture.makeGuild();
    for ( int32 index = 0; index < GuildLimit::kMaxStoragePage + 10; ++index )
    {
        StringBuilder<constant::buffer::kMax64> assetIDBuilder;
        assetIDBuilder.appendFormat( "item.b%#", 100 + index );
        const string          assetID( assetIDBuilder.view() );
        LedgerTransferRequest request = LedgerTransferRequest::makeWithoutPolicy();
        request.addPosting( LedgerHolder::makeMint(), LedgerHolder::makeEscrow( "guild", ServiceKeyUtil::makeHex64( guildID ) ), LedgerAssetID::parseOrEmpty( assetID ), 1 );
        StringBuilder<constant::buffer::kMax64> journalKey;
        journalKey.appendFormat( "test/storage/%#", assetID );
        request._journalKey = journalKey.toString();
        request._reason     = "test.grant";
        LedgerTransferResult result;
        SW_REQUIRE_TRUE( LedgerStore::executeTransfer( fixture._database, request, result ) == LedgerResult::Ok );
    }

    const GuildCompletion capped = fixture.listStorage( kMember, GuildStorageCursor{}, 1000000 );
    SW_REQUIRE_TRUE( capped._result == SocialResult::Ok );
    SW_EXPECT_EQUAL( size_t( GuildLimit::kMaxStoragePage ), capped._listStorage.size() );
    SW_REQUIRE_FALSE( capped._storageNextCursor.isEnd() );
    const GuildCompletion rest = fixture.listStorage( kMember, capped._storageNextCursor, 1000000 );
    SW_EXPECT_EQUAL( size_t( 10 ), rest._listStorage.size() );
    SW_EXPECT_TRUE( rest._storageNextCursor.isEnd() );

    SW_EXPECT_TRUE( fixture.listStorage( kMember, GuildStorageCursor{}, 0 )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.listStorage( kMember, GuildStorageCursor{}, -5 )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.listStorage( kMember, GuildStorageCursor{ LedgerAssetID{}, kMaster } )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.listStorage( kOutside )._result == SocialResult::NotInGuild );
}

/**
 * @brief [GuildLogicTest] 죽은 신청 60 개가 키 앞을 채우고 살아 있는 신청이 50 개면, 새 신청은 PendingLimit 이고 목록은 살아 있는 50 개를 모두 보인다
 * @details 옛 구현은 한 쪽(50)만 읽어 앞의 죽은 신청만 보고 살아 있는 수를 0 으로 셌다 — 상한을 넘겨 받고, 목록은 비었다.
 */
SW_TEST_CASE( GuildLogicTest, ApplicationCapCountsPastDeadApplications )
{
    GuildFixture fixture;
    const uint64 guildID = fixture.makeGuild();
    SW_EXPECT_TRUE( fixture.setOpen( kMaster, true ) == SocialResult::Ok );
    for ( AccountID applicant = 10; applicant < 70; ++applicant ) // 죽은 신청(키가 앞이다)
    {
        GuildRawRecord::putApplication( fixture._database, GuildRawRecord::makePairKey( guildID, applicant ), kNow - Duration::fromMilliseconds( 2000 ), kNow - Duration::fromMilliseconds( 1000 ) );
    }
    for ( AccountID applicant = 1000; applicant < 1000 + static_cast<AccountID>( GuildLimit::kMaxApplication ); ++applicant ) // 살아 있는 신청
    {
        GuildRawRecord::putApplication( fixture._database, GuildRawRecord::makePairKey( guildID, applicant ), kNow, kNow + test::SocialTestPolicy::kWeek );
    }

    SW_EXPECT_TRUE( fixture.run( GuildOperation::Apply, 5000, kInvalidAccountID, "", guildID )._result == SocialResult::PendingLimit );
    const GuildCompletion listed = fixture.run( GuildOperation::ListApplications, kOfficer );
    SW_REQUIRE_TRUE( listed._result == SocialResult::Ok );
    SW_EXPECT_EQUAL( size_t( GuildLimit::kMaxApplication ), listed._listApplication.size() );
}

/**
 * @brief [GuildLogicTest] 맡긴 사람이 떠나면 그가 준 꺼내기 허용을 상한(32)보다 많아도 모두 지운다 — 옛 구현은 한 쪽만 지워 남은 허용이 다시 들어온 멤버에게 살아났다
 */
SW_TEST_CASE( GuildLogicTest, LeavingErasesEveryGrantPastOnePage )
{
    PaidGemPolicy policy;
    GuildFixture  fixture{ policy };
    const uint64  guildID = fixture.makeGuild();
    fixture.grant( kMember, 10, "cur.gem" );
    SW_REQUIRE_TRUE( fixture.transfer( GuildOperation::Deposit, kMember, 10, "test/grant.dep", "cur.gem" )._result == SocialResult::Ok );
    const string prefix = GuildRawRecord::putGrants( fixture._database, guildID, kMember, kOfficer, GuildLimit::kMaxStorageGrant + 8 );

    SW_REQUIRE_TRUE( fixture.runKeyed( GuildOperation::Leave, kMember, kInvalidAccountID, "test/grant.leave" ) == SocialResult::Ok );
    SW_EXPECT_EQUAL( 0, GuildRawRecord::countPrefix( fixture._database, GuildLogic::getGrantTable(), prefix ) );
    SW_EXPECT_EQUAL( int64( 10 ), fixture.getBalanceOf( kMember, "cur.gem" ) );
}

/**
 * @brief [GuildLogicTest] 받은 꺼내기 허용이 한 트랜잭션의 쓰기 상한(64)보다 많아도 내보내기 · 떠나기가 끝나고 받은 허용이 모두 지워진다
 * @details 옛 구현은 받은 허용을 모두 한 커밋에 실어 Invalid 로 멈췄다 — 그 멤버는 탈퇴 말고는 나가지도 내보내지지도 못했다.
 */
SW_TEST_CASE( GuildLogicTest, ManyReceivedGrantsDoNotBlockKickOrLeave )
{
    PaidGemPolicy   policy;
    GuildFixture    fixture{ policy };
    const uint64    guildID     = fixture.makeGuild();
    constexpr int32 kGrantCount = ServiceTransaction::kMaxWriteCount + 6;

    const string officerPrefix = GuildRawRecord::putGrants( fixture._database, guildID, kMember, kOfficer, kGrantCount );
    SW_REQUIRE_TRUE( fixture.runKeyed( GuildOperation::Kick, kMaster, kOfficer, "test/kick.many" ) == SocialResult::Ok );
    SW_EXPECT_EQUAL( 0, GuildRawRecord::countPrefix( fixture._database, GuildLogic::getGrantTable(), officerPrefix ) );

    const string memberPrefix = GuildRawRecord::putGrants( fixture._database, guildID, kMaster, kMember, kGrantCount );
    const string givenPrefix  = GuildRawRecord::putGrants( fixture._database, guildID, kMember, kMaster, 3 ); // 맡긴 적 없이 준 허용 — 옛 구현은 맡긴 사람 기록이 없으면 남겼다
    SW_REQUIRE_TRUE( fixture.runKeyed( GuildOperation::Leave, kMember, kInvalidAccountID, "test/leave.many" ) == SocialResult::Ok );
    SW_EXPECT_EQUAL( 0, GuildRawRecord::countPrefix( fixture._database, GuildLogic::getGrantTable(), memberPrefix ) );
    SW_EXPECT_EQUAL( 0, GuildRawRecord::countPrefix( fixture._database, GuildLogic::getGrantTable(), givenPrefix ) );
}

/**
 * @brief [GuildLogicTest] 혼자 남은 길드장의 계정을 지우면 맡긴 사람 기록이 한 쪽(100)보다 많아도 모두 태우고 지운다 — 옛 구현은 뒤의 몫을 해산한 길드에 남겼다
 */
SW_TEST_CASE( GuildLogicTest, AccountDeletionBurnsEveryShareRecordPastOnePage )
{
    GuildFixture fixture;
    const uint64 guildID = fixture.run( GuildOperation::Create, kOutside, kInvalidAccountID, "Solo" )._info._guildID;
    SW_REQUIRE_TRUE( guildID != 0 );
    constexpr AccountID kLastDepositor = 10 + static_cast<AccountID>( GuildLimit::kMaxMember ) + 20;
    for ( AccountID depositorID = 10; depositorID <= kLastDepositor; ++depositorID )
    {
        GuildRawRecord::putDepositor( fixture._database, GuildRawRecord::makePairKey( guildID, depositorID ), depositorID );
    }
    // 마지막 기록의 몫에 잔액을 둔다 — 한 쪽 밖이다
    StringBuilder<constant::buffer::kMax64> tokenBuilder;
    tokenBuilder.appendFormat( "%#.%#", ServiceKeyUtil::makeHex64( guildID ), ServiceKeyUtil::makeHex64( kLastDepositor ) );
    const string          token( tokenBuilder.view() );
    LedgerTransferRequest request = LedgerTransferRequest::makeWithoutPolicy();
    request.addPosting( LedgerHolder::makeMint(), LedgerHolder::makeEscrow( "guild", token ), LedgerAssetID::parseOrEmpty( "cur.gem" ), 7 );
    request._journalKey = "test/share.last";
    request._reason     = "test.grant";
    LedgerTransferResult result;
    SW_REQUIRE_TRUE( LedgerStore::executeTransfer( fixture._database, request, result ) == LedgerResult::Ok );

    SW_REQUIRE_TRUE( GuildLogic::deleteAccount( fixture._database, kOutside, kNow ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, fixture._database.countRecords( GuildLogic::getDepositorTable() ) );
    vector<LedgerBalance> listShare;
    SW_REQUIRE_TRUE( LedgerStore::listBalances( fixture._database, LedgerHolder::makeEscrow( "guild", token ), listShare ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( listShare.empty() );
}

/**
 * @brief [GuildLogicTest] 납품: 재화를 태워 자금 · 경험치 · 퀘스트를 올린다. 같은 분개 키는 한 번만 적용되고, 잔액 부족 · 하루 상한 · 길드 밖은 아무것도 바꾸지 않는다
 * @details 변이: 재전송 검사를 빼면 자금이 두 번 늘고, 하루 상한 검사를 빼면 셋째 납품이 지나간다.
 */
SW_TEST_CASE( GuildLogicTest, DonationRaisesGuildOnceWithinDailyLimit )
{
    GuildFixture fixture;
    fixture.makeGuild();
    fixture.grant( kMember, 100 );

    const GuildCompletion donated = fixture.donate( kMember, 60, "test/donate.1" );
    SW_REQUIRE_TRUE( donated._result == SocialResult::Ok );
    SW_EXPECT_EQUAL( int64( 90 ), donated._activity._funds );       // 납품 60 + 퀘스트 30
    SW_EXPECT_EQUAL( int64( 110 ), donated._activity._experience ); // 납품 60 + 퀘스트 50
    SW_EXPECT_EQUAL( int64( 60 ), donated._activity._donatedToday );
    SW_EXPECT_EQUAL( int64( 40 ), fixture.getBalanceOf( kMember ) );
    SW_EXPECT_TRUE( fixture.isOnlyBalanceChange( donated, kMember ) );

    const GuildCompletion again = fixture.donate( kMember, 60, "test/donate.1" );
    SW_EXPECT_TRUE( again._result == SocialResult::Ok );
    SW_EXPECT_EQUAL( int64( 90 ), again._activity._funds );
    SW_EXPECT_EQUAL( int64( 40 ), fixture.getBalanceOf( kMember ) );

    SW_EXPECT_TRUE( fixture.donate( kMember, 100, "test/donate.2" )._result != SocialResult::Ok ); // 잔액 부족
    SW_EXPECT_EQUAL( int64( 40 ), fixture.getBalanceOf( kMember ) );

    fixture.grant( kMember, 2000 );
    SW_EXPECT_TRUE( fixture.donate( kMember, 1000, "test/donate.3" )._result == SocialResult::DailyLimit );
    SW_EXPECT_EQUAL( int64( 2040 ), fixture.getBalanceOf( kMember ) );
    SW_EXPECT_TRUE( fixture.donate( kMember, 1000, "test/donate.4", kNow + Duration::fromDays( 1 ) )._result == SocialResult::Ok );

    SW_EXPECT_TRUE( fixture.donate( kOutside, 10, "test/donate.5" )._result == SocialResult::NotInGuild );
}

/** @brief [GuildLogicTest] 요청에 실린 채널 경험치 배율을 출석 경험치에 곱한다 */
SW_TEST_CASE( GuildLogicTest, CheckInUsesExperiencePercent )
{
    GuildFixture fixture;
    fixture.makeGuild();
    const int64  before = fixture.run( GuildOperation::Get, kMember )._info._experience;
    GuildRequest request;
    request._operation         = GuildOperation::CheckIn;
    request._accountID         = kMember;
    request._now               = kNow;
    request._experiencePercent = 200;
    SW_REQUIRE_TRUE( fixture.runRequest( request )._result == SocialResult::Ok );
    SW_EXPECT_EQUAL( before + 100, fixture.run( GuildOperation::Get, kMember )._info._experience ); // 출석 50 의 두 배
}

/** @brief [GuildLogicTest] 출석은 하루 한 번이고, 버프는 임원 이상만 길드 자금 · 레벨 · 동시 수 안에서 켠다. 끝난 버프는 다시 켤 수 있다 */
SW_TEST_CASE( GuildLogicTest, CheckInDailyAndBuffsNeedRoleAndFunds )
{
    GuildFixture fixture;
    fixture.makeGuild();
    const GuildCompletion checked = fixture.act( GuildOperation::CheckIn, kMember );
    SW_REQUIRE_TRUE( checked._result == SocialResult::Ok );
    SW_EXPECT_EQUAL( int64( 20 ), checked._activity._funds );
    SW_EXPECT_TRUE( fixture.act( GuildOperation::CheckIn, kMember )._result == SocialResult::AlreadyCheckedIn );
    SW_EXPECT_TRUE( fixture.act( GuildOperation::CheckIn, kMember, "", kNow + Duration::fromDays( 1 ) )._result == SocialResult::Ok );

    SW_EXPECT_TRUE( fixture.act( GuildOperation::ActivateBuff, kOfficer, "xp_boost" )._result == SocialResult::NotEnoughGuildFunds );
    SW_REQUIRE_TRUE( fixture.act( GuildOperation::CheckIn, kOfficer )._result == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.act( GuildOperation::ActivateBuff, kMember, "xp_boost" )._result == SocialResult::NotAllowed );
    SW_EXPECT_TRUE( fixture.act( GuildOperation::ActivateBuff, kOutside, "xp_boost" )._result == SocialResult::NotInGuild );
    const GuildCompletion activated = fixture.act( GuildOperation::ActivateBuff, kOfficer, "xp_boost" );
    SW_REQUIRE_TRUE( activated._result == SocialResult::Ok );
    SW_EXPECT_EQUAL( int64( 110 ), activated._activity._funds ); // 출석 20 x 3 + 셋째 출석의 퀘스트 100 - 버프 50
    SW_EXPECT_TRUE( fixture.act( GuildOperation::ActivateBuff, kOfficer, "xp_boost" )._result == SocialResult::BuffActive );
    SW_EXPECT_TRUE( fixture.act( GuildOperation::ActivateBuff, kOfficer, "funds_boost" )._result == SocialResult::GuildLevelTooLow );
    SW_EXPECT_TRUE( fixture.act( GuildOperation::ActivateBuff, kOfficer, "no_such" )._result != SocialResult::Ok );

    const UnixMilliseconds expired = kNow + Duration::fromDays( 2 );
    for ( const AccountID accountID : { kMaster, kOfficer, kMember } )
    {
        SW_REQUIRE_TRUE( fixture.act( GuildOperation::CheckIn, accountID, "", expired )._result == SocialResult::Ok );
    }
    SW_EXPECT_TRUE( fixture.act( GuildOperation::ActivateBuff, kOfficer, "xp_boost", expired )._result == SocialResult::Ok );
}

/**
 * @brief [GuildLogicTest] 거점: 빈 거점은 점령하고, 남의 거점은 선전포고해 납품 점수가 많은 쪽이 갖는다. 끝난 뒤 보호 기간이 있고 동점은 방어 승이다
 * @details 변이: 점수를 빼면 방어가 이기고, 보호 기간을 빼면 뺏긴 길드가 곧바로 다시 선전포고한다.
 */
SW_TEST_CASE( GuildLogicTest, BaseWarGoesToTheHigherScoreThenIsProtected )
{
    GuildFixture fixture;
    const uint64 guildID = fixture.makeGuild();
    const uint64 otherID = fixture.makeOtherGuild();
    fixture.grant( kMaster, 200 );
    fixture.grant( kOutside, 300 );
    SW_REQUIRE_TRUE( fixture.donate( kMaster, 60, "test/war.a1" )._result == SocialResult::Ok );
    SW_REQUIRE_TRUE( fixture.donate( kOutside, 60, "test/war.b1" )._result == SocialResult::Ok );

    SW_EXPECT_TRUE( fixture.act( GuildOperation::ClaimBase, kMember, "harbor" )._result == SocialResult::NotAllowed );
    SW_REQUIRE_TRUE( fixture.act( GuildOperation::ClaimBase, kMaster, "harbor" )._result == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture.act( GuildOperation::ClaimBase, kMaster, "harbor" )._result == SocialResult::AlreadyHoldsBase );
    const GuildCompletion declared = fixture.act( GuildOperation::ClaimBase, kOutside, "harbor" );
    SW_REQUIRE_TRUE( declared._result == SocialResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 3 ), declared._activity._listBase.size() );
    SW_EXPECT_EQUAL( guildID, declared._activity._listBase[0]._ownerGuildID );
    SW_EXPECT_EQUAL( otherID, declared._activity._listBase[0]._attackerGuildID );

    SW_REQUIRE_TRUE( fixture.donate( kOutside, 100, "test/war.b2" )._result == SocialResult::Ok );
    SW_REQUIRE_TRUE( fixture.donate( kMaster, 50, "test/war.a2" )._result == SocialResult::Ok );

    const UnixMilliseconds ended = kNow + Duration::fromSeconds( 11 );
    const GuildCompletion  after = fixture.act( GuildOperation::ViewActivity, kMaster, "", ended );
    SW_REQUIRE_TRUE( after._result == SocialResult::Ok );
    SW_EXPECT_EQUAL( otherID, after._activity._listBase[0]._ownerGuildID );
    SW_EXPECT_EQUAL( uint64( 0 ), after._activity._listBase[0]._attackerGuildID );
    SW_EXPECT_TRUE( fixture.act( GuildOperation::ClaimBase, kMaster, "harbor", ended )._result == SocialResult::BaseProtected );

    const UnixMilliseconds later = ended + Duration::fromHours( 2 );
    SW_REQUIRE_TRUE( fixture.act( GuildOperation::ClaimBase, kMaster, "harbor", later )._result == SocialResult::Ok );
    const GuildCompletion tied = fixture.act( GuildOperation::ViewActivity, kMaster, "", later + Duration::fromSeconds( 11 ) );
    SW_EXPECT_EQUAL( otherID, tied._activity._listBase[0]._ownerGuildID ); // 아무도 점수를 못 냈다
}

/** @brief [GuildLogicTest] 성은 거점을 가진 길드만 노리고, 거점과 성은 함께 가진다 */
SW_TEST_CASE( GuildLogicTest, CastleNeedsAHeldNode )
{
    GuildFixture fixture;
    const uint64 guildID = fixture.makeGuild();
    fixture.grant( kMaster, 200 );
    SW_REQUIRE_TRUE( fixture.donate( kMaster, 120, "test/siege.a" )._result == SocialResult::Ok );

    SW_EXPECT_TRUE( fixture.act( GuildOperation::ClaimBase, kMaster, "castle" )._result == SocialResult::NodeRequired );
    SW_REQUIRE_TRUE( fixture.act( GuildOperation::ClaimBase, kMaster, "harbor" )._result == SocialResult::Ok );
    const GuildCompletion both = fixture.act( GuildOperation::ClaimBase, kMaster, "castle" );
    SW_REQUIRE_TRUE( both._result == SocialResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 3 ), both._activity._listBase.size() );
    SW_EXPECT_EQUAL( guildID, both._activity._listBase[0]._ownerGuildID );
    SW_EXPECT_EQUAL( guildID, both._activity._listBase[2]._ownerGuildID );
}

/** @brief [GuildLogicTest] 거점전과 공성전에 함께 끼인 길드의 납품은 두 전쟁의 점수에 모두 더한다 */
SW_TEST_CASE( GuildLogicTest, DonationScoresBothNodeAndSiegeWar )
{
    GuildFixture fixture;
    const uint64 guildID = fixture.makeGuild();
    const uint64 otherID = fixture.makeOtherGuild();
    fixture.grant( kMaster, 200 );
    fixture.grant( kOutside, 300 );
    SW_REQUIRE_TRUE( fixture.donate( kMaster, 120, "test/both.a1" )._result == SocialResult::Ok );
    SW_REQUIRE_TRUE( fixture.donate( kOutside, 120, "test/both.b1" )._result == SocialResult::Ok );
    SW_REQUIRE_TRUE( fixture.act( GuildOperation::ClaimBase, kMaster, "harbor" )._result == SocialResult::Ok );
    SW_REQUIRE_TRUE( fixture.act( GuildOperation::ClaimBase, kMaster, "castle" )._result == SocialResult::Ok );
    SW_REQUIRE_TRUE( fixture.act( GuildOperation::ClaimBase, kOutside, "harbor" )._result == SocialResult::Ok );
    SW_REQUIRE_TRUE( fixture.donate( kOutside, 50, "test/both.b2" )._result == SocialResult::Ok );

    // 거점을 뺏은 길드가 성을 공격하고, 성 주인은 거점을 되찾으려 선전포고한다
    const UnixMilliseconds later = kNow + Duration::fromHours( 2 );
    SW_REQUIRE_TRUE( fixture.act( GuildOperation::ClaimBase, kOutside, "castle", later )._result == SocialResult::Ok );
    SW_REQUIRE_TRUE( fixture.act( GuildOperation::ClaimBase, kMaster, "harbor", later )._result == SocialResult::Ok );
    const GuildCompletion scored = fixture.donate( kMaster, 40, "test/both.a2", later );
    SW_REQUIRE_TRUE( scored._result == SocialResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 3 ), scored._activity._listBase.size() );
    SW_EXPECT_EQUAL( otherID, scored._activity._listBase[0]._ownerGuildID );
    SW_EXPECT_EQUAL( guildID, scored._activity._listBase[0]._attackerGuildID );
    SW_EXPECT_EQUAL( int64( 48 ), scored._activity._listBase[0]._attackerScore ); // 40 에 성(castle)의 전쟁 점수 +20%
    SW_EXPECT_EQUAL( otherID, scored._activity._listBase[2]._attackerGuildID );
    SW_EXPECT_EQUAL( int64( 48 ), scored._activity._listBase[2]._ownerScore );
}

/** @brief [GuildLogicTest] 해산한 길드의 거점은 빈 거점이 된다 */
SW_TEST_CASE( GuildLogicTest, DissolvedGuildFreesItsBase )
{
    GuildFixture fixture;
    fixture.makeGuild();
    fixture.makeOtherGuild();
    fixture.grant( kOutside, 100 );
    fixture.grant( kMaster, 100 );
    SW_REQUIRE_TRUE( fixture.donate( kOutside, 60, "test/free.b" )._result == SocialResult::Ok );
    SW_REQUIRE_TRUE( fixture.donate( kMaster, 60, "test/free.a" )._result == SocialResult::Ok );
    SW_REQUIRE_TRUE( fixture.act( GuildOperation::ClaimBase, kOutside, "harbor" )._result == SocialResult::Ok );
    SW_REQUIRE_TRUE( fixture.run( GuildOperation::Leave, kOutside )._result == SocialResult::Ok );

    const GuildCompletion claimed = fixture.act( GuildOperation::ClaimBase, kMaster, "harbor" );
    SW_REQUIRE_TRUE( claimed._result == SocialResult::Ok );
    SW_EXPECT_EQUAL( uint64( 0 ), claimed._activity._listBase[0]._attackerGuildID ); // 전쟁 없이 점령했다
}

/**
 * @brief [GuildLogicTest] 결함: 거점마다 레코드를 읽어 거점이 트랜잭션 조건 상한을 넘으면 출석 · 납품 · 점령이 모두 실패했다. 거점 수는 설정이 정하고 커밋은 묶이지 않는다
 * @details 거점마다 주인 길드가 달라 주인 확인도 조건 상한을 넘는다. 변이: 거점을 하나씩 읽거나 남의 거점을 커밋 전에 정리하면 출석이 실패한다.
 */
SW_TEST_CASE( GuildLogicTest, ActivityCommitsWithMoreBasesThanTransactionConditions )
{
    constexpr int32 kBaseCount    = ServiceTransaction::kMaxConditionCount + 44;
    constexpr int32 kSeedCount    = ServiceTransaction::kMaxWriteCount;
    constexpr int32 kFirstOwnerID = 1000000; ///< 없는 길드다
    GuildSettings   settings      = test::SocialTestPolicy::makeGuild();
    settings._activity._listBase.clear();
    for ( int32 index = 0; index < kBaseCount; ++index )
    {
        StringBuilder<constant::buffer::kMax32> id;
        id.appendFormat( "base_%#", index );
        GuildBaseDef def;
        def._id       = id.toString();
        def._effect   = GuildEffect::FundsBonus;
        def._cost     = 10;
        def._minLevel = 1;
        settings._activity._listBase.push_back( def );
    }
    GuildFixture fixture{ getAllTransferablePolicy(), settings };
    const uint64 guildID = fixture.makeGuild();
    for ( int32 first = 0; first < kBaseCount; first += kSeedCount )
    {
        ServiceTransaction transaction;
        for ( int32 index = first; index < first + kSeedCount && index < kBaseCount; ++index )
        {
            GuildBaseStoreRecord base;
            base._ownerID = static_cast<uint64>( kFirstOwnerID + index );
            transaction.put( GuildLogic::getBaseTable(), settings._activity._listBase[static_cast<size_t>( index )]._id, base );
        }
        SW_REQUIRE_TRUE( ServiceCommitRunner::commitOnce( fixture._database, transaction ) == ServiceStoreResult::Ok );
    }

    const GuildCompletion checked = fixture.act( GuildOperation::CheckIn, kMember );
    SW_REQUIRE_TRUE( checked._result == SocialResult::Ok );
    SW_REQUIRE_EQUAL( static_cast<size_t>( kBaseCount ), checked._activity._listBase.size() );
    SW_EXPECT_EQUAL( uint64( 0 ), checked._activity._listBase.back()._ownerGuildID ); // 없는 길드의 거점은 빈 거점으로 보인다
    SW_EXPECT_EQUAL( int64( 20 ), checked._activity._funds );

    const string& lastID = settings._activity._listBase.back()._id;
    SW_REQUIRE_TRUE( fixture.act( GuildOperation::ClaimBase, kMaster, lastID )._result == SocialResult::Ok );
    const GuildCompletion activityView = fixture.act( GuildOperation::ViewActivity, kMember );
    SW_REQUIRE_TRUE( activityView._result == SocialResult::Ok );
    SW_EXPECT_EQUAL( guildID, activityView._activity._listBase.back()._ownerGuildID );
}

/** @brief [GuildLogicTest] 찾기는 가입을 받는 길드와 살아 있는 초대를 길드 없는 계정에 준다 */
SW_TEST_CASE( GuildLogicTest, BrowseListsOpenGuildsAndInvites )
{
    GuildFixture fixture;
    const uint64 guildID = fixture.makeGuild();
    SW_EXPECT_TRUE( fixture.act( GuildOperation::Browse, kOutside )._browse._listOpen.empty() );
    SW_REQUIRE_TRUE( fixture.setOpen( kOfficer, true ) == SocialResult::Ok );
    SW_REQUIRE_TRUE( fixture.run( GuildOperation::Invite, kMaster, kOutside )._result == SocialResult::Ok );

    const GuildCompletion listed = fixture.act( GuildOperation::Browse, kOutside );
    SW_REQUIRE_TRUE( listed._result == SocialResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), listed._browse._listOpen.size() );
    SW_REQUIRE_EQUAL( size_t( 1 ), listed._browse._listInvite.size() );
    SW_EXPECT_EQUAL( guildID, listed._browse._listInvite[0]._guildID );
    SW_EXPECT_EQUAL( uint64( 0 ), listed._browse._myGuildID );
}

/** @brief [GuildLogicTest] 결함: 퀘스트 · 버프 16 개와 거점 8 개에서 막혔다. 수는 서버 설정이 정하고 활동 응답이 전부 싣는다 */
SW_TEST_CASE( GuildLogicTest, ActivityListsPastTheOldCapRoundTrip )
{
    constexpr int32   kEntryCount = 40;
    GuildActivityInfo info;
    for ( int32 index = 0; index < kEntryCount; ++index )
    {
        StringBuilder<constant::buffer::kMax32> id;
        id.appendFormat( "entry_%#", index );
        info._listQuest.emplace_back()._id = id.toString();
        info._listBuff.emplace_back()._id  = id.toString();
        info._listBase.emplace_back()._id  = id.toString();
    }
    test::NetBodyTestUtil::expectPayloadRoundTrips( info );
}

/** @brief [GuildLogicTest] 활동 설정은 겹치는 id 와 화폐가 아닌 납품 자산을 거절한다 */
SW_TEST_CASE( GuildLogicTest, ActivityPolicyRejectsBadData )
{
    GuildActivitySettings policy = test::SocialTestPolicy::makeActivity();
    SW_EXPECT_TRUE( policy.validate().has_value() );
    policy._listBase[1]._id = "harbor";
    SW_EXPECT_TRUE( policy.validate().has_value() == false );
    policy           = test::SocialTestPolicy::makeActivity();
    policy._currency = "item.ore";
    SW_EXPECT_TRUE( policy.validate().has_value() == false );
}

SW_TEST_FILE_END()
