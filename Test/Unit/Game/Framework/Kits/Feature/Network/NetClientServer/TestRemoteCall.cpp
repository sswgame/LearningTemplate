#include "pch.h"

#define SW_TEST_INTERNAL // 상한 가드(`ScopedNetStateLimit`)가 넷 세션의 상한을 직접 바꾼다

#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Time/Clock.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/RemoteCallClient.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/RemoteCallServer.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Reflection/FunctionInfo.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Engine/Network/Session/ScopedNetStateLimit.h"
#include "Unit/Foundation/Network/FakeNetPeers.h"
#include "Unit/Foundation/Network/LoopbackCluster.h"
#include "Unit/Foundation/Network/Message/NetMessageWriterTestAccess.h"
#include "Unit/Foundation/Network/NetTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <limits>

namespace sw
{
    /** @brief 열거형 인자의 왕복을 보는 열거형입니다. */
    ENUM()
    enum class RemoteCallTestMode : uint8
    {
        Quiet,
        Loud,
    };

    /** @brief 서버 쪽 대상 — 신뢰 · 검증 함수, 비신뢰 함수, 원격으로 부를 수 없는 로컬 함수, 서버가 부르는 클라이언트 함수를 하나씩 둡니다. */
    REFLECT()
    struct RemoteCallTestAvatar
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _lastTargetID{ 0 };
        PROPERTY()
        int32 _totalPower{ 0 };
        PROPERTY()
        float32 _movedDistance{ 0.0f };
        PROPERTY()
        int32 _localApplyCount{ 0 };
        PROPERTY()
        int32 _shownHealth{ 0 };
        PROPERTY()
        int32 _lastMarkerID{ 0 };
        PROPERTY()
        uint64 _lastBigID{ 0 };
        PROPERTY()
        float64 _lastNumber{ 0.0 };
        PROPERTY()
        string _lastText{};
        PROPERTY()
        RemoteCallTestMode _lastMode{ RemoteCallTestMode::Quiet };
        PROPERTY()
        bool _bLastFlag{ false }; // NOLINT(sw-bool-flag): 집합체다(중괄호로 만든다)

        /** @brief 모든 인자 꼴을 하나씩 받아 적습니다. */
        FUNCTION( Server, Reliable, Validate )
        void recordArguments( uint64 bigID, float64 number, const string& text, bool bFlag, RemoteCallTestMode mode )
        {
            _lastBigID  = bigID;
            _lastNumber = number;
            _lastText   = text;
            _bLastFlag  = bFlag;
            _lastMode   = mode;
        }

        /** @brief `recordArguments` 의 검증 짝 — 인자 꼴을 그대로 보는 테스트라 모두 받습니다. */
        FUNCTION()
        bool validateRecordArguments( uint64 bigID, float64 number, const string& text, bool bFlag, RemoteCallTestMode mode ) const
        {
            (void)bigID;
            (void)number;
            (void)text;
            (void)bFlag;
            (void)mode;
            return true;
        }

        /** @brief 검증을 지난 공격 — 대상과 힘을 적습니다. */
        FUNCTION( Server, Reliable, Validate )
        void attackTarget( int32 targetID, int32 power )
        {
            _lastTargetID = targetID;
            _totalPower += power;
        }

        /** @brief `attackTarget` 의 검증 짝 — 힘은 0 ~ 50 이어야 합니다(밖이면 조작이다). */
        FUNCTION()
        bool validateAttackTarget( int32 targetID, int32 power ) const { return targetID > 0 && 0 <= power && power <= 50; }

        /** @brief 비신뢰 이동 — 잃어도 되는 호출입니다. */
        FUNCTION( Server, Validate )
        void moveStep( float32 distance ) { _movedDistance += distance; }
        /** @brief `moveStep` 의 검증 짝 — 모두 받습니다. */
        FUNCTION()
        bool validateMoveStep( float32 distance ) const
        {
            (void)distance;
            return true;
        }

        /** @brief 함수별 상한이 있는 표시 놓기 — 연결마다 초당 2 번입니다(`MaxCallsPerSecond`). */
        FUNCTION( Server, Validate, MaxCallsPerSecond = 2 )
        void placeMarker( int32 markerID ) { _lastMarkerID = markerID; }
        /** @brief `placeMarker` 의 검증 짝 — 모두 받습니다(상한 테스트라 값은 보지 않는다). */
        FUNCTION()
        bool validatePlaceMarker( int32 markerID ) const
        {
            (void)markerID;
            return true;
        }

        /** @brief 원격 역할이 없는 함수 — 서버가 원격으로 받지 않습니다. */
        FUNCTION()
        void applyLocal( int32 amount ) { _localApplyCount += amount; }

        /** @brief 서버가 주인 클라이언트에게 부르는 함수입니다. */
        FUNCTION( Client, Reliable )
        void receiveHealth( int32 health ) { _shownHealth = health; }
    };

    /** @brief `Validate` 인데 짝이 없는 대상 — 등록이 거절해야 합니다. */
    REFLECT()
    struct RemoteCallTestMissingValidator
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _value{ 0 };

        /** @brief 짝 `validateAct` 가 없습니다. */
        FUNCTION( Server, Reliable, Validate )
        void act( int32 value ) { _value = value; }
    };

    /** @brief 인자를 받는데 `Validate` 가 없는 서버 함수 — 등록이 거절해야 합니다. */
    REFLECT()
    struct RemoteCallTestServerWithoutValidate
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _value{ 0 };

        /** @brief 검증 짝이 없는 서버 함수입니다. */
        FUNCTION( Server, Reliable )
        void act( int32 value ) { _value = value; }
    };

    /** @brief 실을 수 없는 인자(벡터)를 받는 원격 함수 — 등록이 거절해야 합니다. */
    REFLECT()
    struct RemoteCallTestVectorArgument
    {
        REFLECT_BODY();

        PROPERTY()
        float3 _position{};

        /** @brief 벡터 인자는 원격 인자가 될 수 없습니다. */
        FUNCTION( Server, Reliable, Validate )
        void place( float3 position ) { _position = position; }
        /** @brief `place` 의 검증 짝 — 인자 꼴만 거절되게 짝은 맞춘다. */
        FUNCTION()
        bool validatePlace( float3 position ) const
        {
            (void)position;
            return true;
        }
    };

    /** @brief `Client` 함수에 함수별 상한을 적은 대상 — 서버가 지킬 수 없으므로 등록이 거절해야 합니다. */
    REFLECT()
    struct RemoteCallTestClientRate
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _shownValue{ 0 };

        FUNCTION( Client, MaxCallsPerSecond = 3 )
        void receiveValue( int32 value ) { _shownValue = value; }
    };

    /** @brief 이름(`hashed_string`) 인자를 받는 서버 함수 — 클라이언트 글을 이름 풀에 영영 넣으므로 등록이 거절해야 합니다. */
    REFLECT()
    struct RemoteCallTestNameArgument
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _calledCount{ 0 };

        FUNCTION( Server, Reliable, Validate )
        void pick( const hashed_string& name )
        {
            (void)name;
            ++_calledCount;
        }
        /** @brief `pick` 의 검증 짝 — 인자 꼴만 거절되게 짝은 맞춘다. */
        FUNCTION()
        bool validatePick( const hashed_string& name ) const
        {
            (void)name;
            return true;
        }
    };

    /** @brief 서버가 연결된 모든 클라이언트에게 부르는 함수(`Multicast`)를 가진 대상입니다. */
    REFLECT()
    struct RemoteCallTestBroadcast
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _shownValue{ 0 };

        FUNCTION( Multicast, Reliable )
        void receiveAnnouncement( int32 value ) { _shownValue = value; }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestRemoteCall )

// 반사 함수 호출 — `FUNCTION( Server · Client · Reliable · Validate )` 메타데이터가 주인 · 역할 · 채널 · 검증 정책으로 실제 선을 지나 지켜지는가.

using namespace sw;

namespace
{
    /** @struct RemoteCallServerTestAccess @brief `RemoteCallServer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RemoteCallServerTestAccess
    {
        static constexpr const utf8* kHasSessionTarget = "hasSessionTarget";

        static bool hasSessionTarget( const RemoteCallServer& self, int32 connectionID ) { return test::ReflectedMethod<bool( int32 )>::call( self, kHasSessionTarget, connectionID ); }
    };

    /** @struct RemoteCallTargetsTestAccess @brief `RemoteCallTargets` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RemoteCallTargetsTestAccess
    {
        static constexpr const utf8* kGetOrCreateFunctionTable = "getOrCreateFunctionTable";

        static RemoteCallTargets::FunctionTable& getOrCreateFunctionTable( const RemoteCallTargets& self, const TypeInfo& type ) { return test::ReflectedMethod<RemoteCallTargets::FunctionTable&( const TypeInfo& )>::call( self, kGetOrCreateFunctionTable, type ); }
    };

    constexpr const utf8* kClientInvokedCountField = "_invokedCount"; ///< `RemoteCallClient` 의 `PROPERTY( NoSave )` 칸

    constexpr uint32      kAvatarID           = 11;
    constexpr const utf8* kServerTargetsField = "_targets"; ///< `RemoteCallServer` 의 `PROPERTY( NoSave )` 칸

    /** @brief 서버에 그 번호의 대상이 등록돼 있으면 true 입니다. */
    bool hasServerTarget( const RemoteCallServer& server, uint32 targetID )
    {
        return test::ReflectedFieldRead::readReference<RemoteCallTargets>( server, kServerTargetsField ).findTarget( targetID ) != nullptr;
    }

    /** @brief 서버가 센 호출 결과입니다(`PROPERTY( NoSave )` 칸). */
    const RemoteCallStats& readServerStats( const RemoteCallServer& server )
    {
        return test::ReflectedFieldRead::readReference<RemoteCallStats>( server, "_stats" );
    }

    /** @brief 테스트가 넘기지 않는 한 상한에 닿지 않는 호출률이다(한 테스트의 호출이 수십 개 안이다). */
    const RemoteCallServer::Desc kRoomyCallLimit{ 1000, Duration::fromSeconds( 1 ) };

    /** @brief 서버 하나와 클라이언트 하나를 루프백으로 잇고, 받은 메시지를 받은 채널 그대로 넘깁니다. */
    struct RemoteCallTestFixture
    {
        test::LoopbackCluster _cluster{ 11u };
        NetMessageRouter      _serverRouter; ///< 월드 세대만 쓴다(메시지는 직접 전달한다)
        NetMessageRouter      _clientRouter;
        ManualClock           _callClock{ MonotonicMilliseconds{ 0 } };
        RemoteCallServer      _server;
        RemoteCallClient      _client;
        RemoteCallTestAvatar  _serverAvatar;
        RemoteCallTestAvatar  _clientAvatar;
        int32                 _connectionID{ -1 };
        vector<Subscription>  _listRegistration;

        explicit RemoteCallTestFixture( const RemoteCallServer::Desc& callLimit = kRoomyCallLimit )
        {
            SW_EXPECT_TRUE( _cluster.connectSingleClient( 4300, 4400 ) );
            SW_EXPECT_TRUE( _server.initialize( &_cluster.getServer(), _serverRouter, callLimit ) );
            _server.setClock( _callClock ); // 버킷이 다시 차지 않는다 — 상한 판정이 실행 속도(ASan)에 달리지 않게
            _client.initialize( &_cluster.getClient( 0 ), _clientRouter );
            _connectionID = _cluster.findSingleServerConnection();
            SW_EXPECT_TRUE( _connectionID >= 0 );
        }

        /** @brief 등록 @p registration 을 fixture 가 쥡니다. 등록하지 못했으면 false 입니다. */
        [[nodiscard]] bool hold( Subscription registration )
        {
            const bool bActive = registration.isActive();
            _listRegistration.push_back( std::move( registration ) );
            return bActive;
        }

        void pollUntilDelivered()
        {
            _cluster.deliver( [this]( int32 connectionID, const SecretBuffer& buffer, NetChannelType channel )
            { (void)test::NetTestUtil::dispatchTo( _server, connectionID, buffer, channel ); }, [this]( const SecretBuffer& buffer, NetChannelType channel )
            { (void)test::NetTestUtil::dispatchTo( _client, 0, buffer, channel ); }, 8 );
        }

        /** @brief 클라이언트를 거치지 않고 손으로 짠 호출을 서버에 넘깁니다(조작한 클라이언트의 흉내). */
        NetHandleResult craftCall( uint32 targetID, string_view functionName, const vector<int64>& listInteger, NetChannelType channel )
        {
            RemoteCallBody body;
            body._listInteger = listInteger;
            return craftCallWith( targetID, functionName, std::move( body ), channel );
        }

        /** @brief 실수 하나를 받는 함수(`moveStep`)의 손 호출입니다. */
        NetHandleResult craftFloatCall( uint32 targetID, string_view functionName, float32 number, NetChannelType channel )
        {
            RemoteCallBody body;
            body._listNumber = { static_cast<float64>( number ) };
            return craftCallWith( targetID, functionName, std::move( body ), channel );
        }

        /** @brief 인자 목록을 채운 본문에 대상 · 함수를 적어 서버에 넘깁니다. */
        NetHandleResult craftCallWith( uint32 targetID, string_view functionName, RemoteCallBody body, NetChannelType channel )
        {
            body._sequence        = 1;
            body._targetID        = targetID;
            body._worldGeneration = _serverRouter.getWorldGeneration();
            body._functionID      = hashed_string::computeHash( functionName ); // 함수 번호 = 이름 해시(`RemoteCallTargets::getFunctionID`)
            NetMessageWriter messageWriter;
            if ( messageWriter.writeMessage<NetRemoteCallMessage::Table, NetRemoteCallInvokeMessage>( body, channel ) == false )
                return NetHandleResult::NotMine; // 실을 수 없는 본문이다 — 서버에 닿지 않았다
            return test::NetTestUtil::dispatchTo( _server, _connectionID, NetMessageWriterTestAccess::getBytes( messageWriter ), channel );
        }
    };
} // namespace

/** @brief [RemoteCallTest] 주인 클라이언트가 부른 신뢰 · 검증 함수는 검증 짝을 지나 서버의 몸까지 간다. */
SW_TEST_CASE( RemoteCallTest, OwnerCallRunsTheServerFunction )
{
    RemoteCallTestFixture fixture;
    SW_REQUIRE_TRUE( fixture.hold( fixture._server.registerTarget( kAvatarID, *RemoteCallTestAvatar::StaticType(), &fixture._serverAvatar, fixture._connectionID ) ) );

    const uint32 sequence = fixture._client.callServer( kAvatarID, *RemoteCallTestAvatar::StaticType(), "attackTarget", { ReflectedValue::make( int32{ 7 } ), ReflectedValue::make( int32{ 20 } ) } );
    SW_EXPECT_NOT_EQUAL( 0u, sequence );
    fixture.pollUntilDelivered();

    SW_EXPECT_EQUAL( 7, fixture._serverAvatar._lastTargetID );
    SW_EXPECT_EQUAL( 20, fixture._serverAvatar._totalPower );
    SW_EXPECT_EQUAL( uint64{ 1 }, readServerStats( fixture._server )._invokedCount );
    SW_EXPECT_EQUAL( uint64{ 0 }, readServerStats( fixture._server )._violationCount );
}

/** @brief [RemoteCallTest] `Reliable` 이 없는 함수는 비신뢰로 가서 그대로 불린다. */
SW_TEST_CASE( RemoteCallTest, UnreliableFunctionTravelsUnreliable )
{
    RemoteCallTestFixture fixture;
    SW_REQUIRE_TRUE( fixture.hold( fixture._server.registerTarget( kAvatarID, *RemoteCallTestAvatar::StaticType(), &fixture._serverAvatar, fixture._connectionID ) ) );
    SW_EXPECT_NOT_EQUAL( 0u, fixture._client.callServer( kAvatarID, *RemoteCallTestAvatar::StaticType(), "moveStep", { ReflectedValue::make( 2.5f ) } ) );
    fixture.pollUntilDelivered();
    SW_EXPECT_NEAR( 2.5, fixture._serverAvatar._movedDistance, 1e-4 );
}

/** @brief [RemoteCallTest] 인자는 종류별 목록으로 오간다 — 정수 끝값 · uint64 · float64 · 글 · bool · 열거형이 바이트 손실 없이 같은 값으로 닿는다. */
SW_TEST_CASE( RemoteCallTest, ArgumentsTravelAsTypedBinary )
{
    RemoteCallTestFixture fixture;
    SW_REQUIRE_TRUE( fixture.hold( fixture._server.registerTarget( kAvatarID, *RemoteCallTestAvatar::StaticType(), &fixture._serverAvatar, fixture._connectionID ) ) );
    const uint64  bigID  = 0xFEDCBA9876543210ull;
    const float64 number = 0.1 + 0.2; // 글로는 짧게 줄던 값이다
    SW_EXPECT_NOT_EQUAL( 0u, fixture._client.callServer( kAvatarID, *RemoteCallTestAvatar::StaticType(), "recordArguments",
                                                         { ReflectedValue::make( bigID ), ReflectedValue::make( number ), ReflectedValue::makeText( "가 나" ), ReflectedValue::make( true ),
                                                           ReflectedValue::make( RemoteCallTestMode::Loud ) } ) );
    fixture.pollUntilDelivered();
    SW_EXPECT_EQUAL( bigID, fixture._serverAvatar._lastBigID );
    SW_EXPECT_TRUE( number == fixture._serverAvatar._lastNumber );
    SW_EXPECT_TRUE( fixture._serverAvatar._lastText == "가 나" );
    SW_EXPECT_TRUE( fixture._serverAvatar._lastMode == RemoteCallTestMode::Loud );
    SW_EXPECT_TRUE( fixture._serverAvatar._bLastFlag );

    // 등록되지 않은 열거자는 거절이고, 종류가 어긋난 목록 · bool 자리의 2 는 깨진 호출이다. 어느 것도 몸에 닿지 않는다.
    RemoteCallBody unknownMode;
    unknownMode._listUnsigned = { bigID };
    unknownMode._listNumber   = { 1.0 };
    unknownMode._listText.emplace_back();
    unknownMode._listInteger = { 0, 99 }; // bool, 열거형
    SW_EXPECT_TRUE( fixture.craftCallWith( kAvatarID, "recordArguments", unknownMode, NetChannelType::ReliableOrdered ) == NetHandleResult::Handled );
    RemoteCallBody wrongType = unknownMode;
    wrongType._listNumber.clear();
    wrongType._listInteger = { 0, 0, 0 };
    SW_EXPECT_TRUE( fixture.craftCallWith( kAvatarID, "recordArguments", wrongType, NetChannelType::ReliableOrdered ) == NetHandleResult::Malformed );
    RemoteCallBody wrongFlag = unknownMode;
    wrongFlag._listInteger   = { 2, 0 };
    SW_EXPECT_TRUE( fixture.craftCallWith( kAvatarID, "recordArguments", wrongFlag, NetChannelType::ReliableOrdered ) == NetHandleResult::Malformed );
    SW_EXPECT_EQUAL( uint64{ 1 }, readServerStats( fixture._server )._invokedCount );
    SW_EXPECT_EQUAL( uint64{ 1 }, readServerStats( fixture._server )._rejectedCount );
}

/** @brief [RemoteCallTest] 검증 짝이 거짓이면 몸을 부르지 않고 그 연결을 끊는다(언리얼 WithValidation). */
SW_TEST_CASE( RemoteCallTest, FailedValidationDisconnects )
{
    RemoteCallTestFixture fixture;
    SW_REQUIRE_TRUE( fixture.hold( fixture._server.registerTarget( kAvatarID, *RemoteCallTestAvatar::StaticType(), &fixture._serverAvatar, fixture._connectionID ) ) );
    SW_EXPECT_LOG( "RemoteCall.ValidationFailed" );
    // 정직한 클라이언트도 이 호출을 보낼 수 있다(검증은 서버 몫) — 망을 더 돌리지 않고 서버 쪽만 본다.
    SW_EXPECT_TRUE( fixture.craftCall( kAvatarID, "attackTarget", { 7, 99 }, NetChannelType::ReliableOrdered ) == NetHandleResult::Handled );
    SW_EXPECT_EQUAL( 0, fixture._serverAvatar._totalPower );
    SW_EXPECT_EQUAL( uint64{ 1 }, readServerStats( fixture._server )._validationFailedCount );
    SW_EXPECT_EQUAL( uint64{ 0 }, readServerStats( fixture._server )._invokedCount );
    SW_EXPECT_TRUE( fixture._cluster.getServer().getConnectionState( fixture._connectionID ) != NetConnectionState::Connected );
}

/** @brief [RemoteCallTest] 주인이 아닌 연결의 호출은 남의 대상을 움직이려는 것이라 끊는다. */
SW_TEST_CASE( RemoteCallTest, NonOwnerIsDisconnected )
{
    RemoteCallTestFixture fixture;
    SW_REQUIRE_TRUE( fixture.hold( fixture._server.registerTarget( kAvatarID, *RemoteCallTestAvatar::StaticType(), &fixture._serverAvatar, fixture._connectionID + 1000 ) ) );
    SW_EXPECT_LOG( "RemoteCall.Violation" );
    SW_EXPECT_TRUE( fixture.craftCall( kAvatarID, "attackTarget", { 7, 20 }, NetChannelType::ReliableOrdered ) == NetHandleResult::Handled );
    SW_EXPECT_EQUAL( 0, fixture._serverAvatar._totalPower );
    SW_EXPECT_EQUAL( uint64{ 1 }, readServerStats( fixture._server )._violationCount );
}

/** @brief [RemoteCallTest] 원격 역할이 없는 함수 · `Client` 함수는 클라이언트가 보내지 않고, 조작한 호출은 서버가 끊는다. */
SW_TEST_CASE( RemoteCallTest, OnlyServerFunctionsAreCallable )
{
    RemoteCallTestFixture fixture;
    SW_REQUIRE_TRUE( fixture.hold( fixture._server.registerTarget( kAvatarID, *RemoteCallTestAvatar::StaticType(), &fixture._serverAvatar, fixture._connectionID ) ) );
    SW_EXPECT_LOG( "RemoteCall.ServerCallRefused" );
    SW_EXPECT_EQUAL( 0u, fixture._client.callServer( kAvatarID, *RemoteCallTestAvatar::StaticType(), "applyLocal", { ReflectedValue::make( int32{ 5 } ) } ) );
    SW_EXPECT_LOG( "RemoteCall.Violation" );
    SW_EXPECT_TRUE( fixture.craftCall( kAvatarID, "applyLocal", { 5 }, NetChannelType::ReliableOrdered ) == NetHandleResult::Handled );
    SW_EXPECT_EQUAL( 0, fixture._serverAvatar._localApplyCount );
    SW_EXPECT_EQUAL( uint64{ 1 }, readServerStats( fixture._server )._violationCount );
}

/** @brief [RemoteCallTest] `Reliable` 함수가 비신뢰 채널로 오면 보내는 쪽 규칙을 어긴 것이라 끊는다. */
SW_TEST_CASE( RemoteCallTest, ReliableFunctionOnUnreliableChannelIsRefused )
{
    RemoteCallTestFixture fixture;
    SW_REQUIRE_TRUE( fixture.hold( fixture._server.registerTarget( kAvatarID, *RemoteCallTestAvatar::StaticType(), &fixture._serverAvatar, fixture._connectionID ) ) );
    SW_EXPECT_LOG( "RemoteCall.Violation" );
    SW_EXPECT_TRUE( fixture.craftCall( kAvatarID, "attackTarget", { 7, 20 }, NetChannelType::Unreliable ) == NetHandleResult::Handled );
    SW_EXPECT_EQUAL( 0, fixture._serverAvatar._totalPower );
}

/** @brief [RemoteCallTest] 없는 대상 · 함수 · 그 타입에 들지 않는 인자(int32 밖)는 끊지 않고 같은 순번으로 거절을 알린다. */
SW_TEST_CASE( RemoteCallTest, UnknownTargetAndBadArgumentsAreRejected )
{
    RemoteCallTestFixture fixture;
    SW_REQUIRE_TRUE( fixture.hold( fixture._server.registerTarget( kAvatarID, *RemoteCallTestAvatar::StaticType(), &fixture._serverAvatar, fixture._connectionID ) ) );
    const uint32 sequence = fixture._client.callServer( 999, *RemoteCallTestAvatar::StaticType(), "moveStep", { ReflectedValue::make( 1.0f ) } );
    SW_REQUIRE_TRUE( sequence != 0u );
    fixture.pollUntilDelivered();
    SW_EXPECT_TRUE( fixture.craftCall( kAvatarID, "attackTarget", { int64{ 1 } << 40, 20 }, NetChannelType::ReliableOrdered ) == NetHandleResult::Handled );
    SW_EXPECT_TRUE( fixture.craftCall( kAvatarID, "noSuchFunction", {}, NetChannelType::ReliableOrdered ) == NetHandleResult::Handled );
    fixture.pollUntilDelivered();

    vector<RemoteCallRejectedBody> listNotification;
    fixture._client.pollRejections( listNotification );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listNotification.size() );
    SW_EXPECT_EQUAL( sequence, listNotification[0]._sequence );
    SW_EXPECT_TRUE( listNotification[0]._error == RemoteCallError::UnknownTarget );
    SW_EXPECT_TRUE( listNotification[1]._error == RemoteCallError::ArgumentMismatch );
    SW_EXPECT_TRUE( listNotification[2]._error == RemoteCallError::UnknownFunction );
    SW_EXPECT_EQUAL( uint64{ 0 }, readServerStats( fixture._server )._violationCount );
    SW_EXPECT_EQUAL( uint64{ 3 }, readServerStats( fixture._server )._rejectedCount );
}

/** @brief [RemoteCallTest] 서버가 주인 클라이언트의 `Client` 함수를 부른다. 서버는 `Server` 함수를 클라이언트에 보내지 않는다. */
SW_TEST_CASE( RemoteCallTest, ServerCallsTheOwnerClientFunction )
{
    RemoteCallTestFixture fixture;
    SW_REQUIRE_TRUE( fixture.hold( fixture._server.registerTarget( kAvatarID, *RemoteCallTestAvatar::StaticType(), &fixture._serverAvatar, fixture._connectionID ) ) );
    SW_REQUIRE_TRUE( fixture.hold( fixture._client.registerTarget( kAvatarID, *RemoteCallTestAvatar::StaticType(), &fixture._clientAvatar ) ) );
    SW_EXPECT_TRUE( fixture._server.callClient( kAvatarID, "receiveHealth", { ReflectedValue::make( int32{ 42 } ) } ) );
    SW_EXPECT_LOG( "RemoteCall.ClientCallRefused" );
    SW_EXPECT_FALSE( fixture._server.callClient( kAvatarID, "attackTarget", { ReflectedValue::make( int32{ 1 } ), ReflectedValue::make( int32{ 1 } ) } ) );
    fixture.pollUntilDelivered();
    SW_EXPECT_EQUAL( 42, fixture._clientAvatar._shownHealth );
    SW_EXPECT_EQUAL( uint64{ 1 }, sw::test::ReflectedFieldRead::read<uint64>( fixture._client, kClientInvokedCountField ) );
}

/**
 * @brief [RemoteCallTest] 서버가 부른 `Multicast` 함수는 대상의 주인만이 아니라 연결된 모든 클라이언트에게 간다
 * @details 음성 대조: 주인 연결에만 보내던 판은 보낸 메시지가 하나라 진다.
 */
SW_TEST_CASE( RemoteCallTest, MulticastReachesEveryClient )
{
    test::FakeNetPeers peers{ NetPeerRole::Server };
    peers.connectInWorld( 1 );
    peers.connectInWorld( 2 );
    NetMessageRouter router; // 월드 세대만 쓴다(메시지는 직접 전달한다)
    RemoteCallServer server;
    SW_REQUIRE_TRUE( server.initialize( &peers, router, kRoomyCallLimit ) );
    RemoteCallTestBroadcast target;
    const Subscription      registration = server.registerTarget( kAvatarID, *RemoteCallTestBroadcast::StaticType(), &target, 1 );
    SW_REQUIRE_TRUE( registration.isActive() );
    SW_EXPECT_TRUE( server.callClient( kAvatarID, "receiveAnnouncement", { ReflectedValue::make( int32{ 7 } ) } ) );
    const vector<test::FakeNetPeers::Sent> listSent = peers.takeSent();
    SW_REQUIRE_EQUAL( size_t{ 2 }, listSent.size() );
    SW_EXPECT_TRUE( listSent[0]._connectionID != listSent[1]._connectionID );
}

/**
 * @brief [RemoteCallTest] 서버 함수는 이름(`hashed_string`) 인자를 받지 않는다 — 받은 글마다 전역 이름 풀이 영영 자란다(클라이언트가 고르는 메모리)
 * @details 음성 대조: 이름도 글 인자로 실으므로 계약 검사가 지나가 등록이 붙는다.
 */
SW_TEST_CASE( RemoteCallTest, ServerFunctionRefusesNameArgument )
{
    RemoteCallServer           server;
    RemoteCallTestNameArgument target;
    SW_EXPECT_LOG( "RemoteCall.ServerNameArgument" );
    SW_EXPECT_FALSE( server.registerTarget( kAvatarID, *RemoteCallTestNameArgument::StaticType(), &target, 1 ).isActive() );
}

/** @brief [RemoteCallTest] 계약을 어긴 타입(검증 짝 없음 · 인자 있는 서버 함수의 검증 없음 · 실을 수 없는 인자)은 등록되지 않는다 — 실행 중에 부를 수 없는 함수를 발견하지 않는다. */
SW_TEST_CASE( RemoteCallTest, RegistrationChecksTheContract )
{
    RemoteCallServer               server;
    RemoteCallTestMissingValidator missing;
    RemoteCallTestVectorArgument   vectorArgument;
    SW_EXPECT_LOG( "RemoteCall.ValidatorMissing" );
    SW_EXPECT_FALSE( server.registerTarget( 1, *RemoteCallTestMissingValidator::StaticType(), &missing, 0 ).isActive() );
    SW_EXPECT_LOG( "RemoteCall.ParameterNotWire" );
    SW_EXPECT_FALSE( server.registerTarget( 2, *RemoteCallTestVectorArgument::StaticType(), &vectorArgument, 0 ).isActive() );
    RemoteCallTestServerWithoutValidate withoutValidate;
    SW_EXPECT_LOG( "RemoteCall.ServerFunctionNotValidated" );
    SW_EXPECT_FALSE( server.registerTarget( 4, *RemoteCallTestServerWithoutValidate::StaticType(), &withoutValidate, 0 ).isActive() );
    SW_EXPECT_FALSE( hasServerTarget( server, 1 ) );
    SW_EXPECT_FALSE( hasServerTarget( server, 2 ) );
    SW_EXPECT_FALSE( hasServerTarget( server, 4 ) );

    RemoteCallTestAvatar avatar;
    const Subscription   registered = server.registerTarget( 3, *RemoteCallTestAvatar::StaticType(), &avatar, 0 );
    SW_EXPECT_TRUE( registered.isActive() );
    SW_EXPECT_LOG( "RemoteCall.ServerTargetRefused" );
    SW_EXPECT_FALSE( server.registerTarget( 3, *RemoteCallTestAvatar::StaticType(), &avatar, 0 ).isActive() );
}

/**
 * @brief [RemoteCallTest] 장비 컴포넌트의 가방 명령은 원격 호출 계약을 지키고(인자가 있는 서버 함수마다 검증 짝 · 이름은 글 인자), 주기는 서버 함수가 아니다
 * @details 주기(`giveItem`)가 서버 함수면 클라이언트가 아이템을 만들어 낸다 — 서버 · 개발 명령만 부른다.
 */
SW_TEST_CASE( RemoteCallTest, InventoryCommandsKeepTheContract )
{
    RemoteCallTargets targets;
    const TypeInfo&   type = *CharacterEquipmentComponent::StaticType();
    SW_REQUIRE_TRUE( targets.validateRemoteCallContract( type, FunctionNetRole::Server ) );

    for ( const utf8* pRemote : { "moveItem", "pickUpItem" } )
    {
        const FunctionInfo* const pFunction = type.findMethod( hashed_string( pRemote ) );
        SW_REQUIRE_NOT_NULL( pFunction );
        SW_EXPECT_TRUE( pFunction->_metadata->_netRole == FunctionNetRole::Server );
        SW_EXPECT_NOT_NULL( targets.findFunctionByID( type, hashed_string::computeHash( pRemote ) )._pValidator );
    }
    const FunctionInfo* const pGive = type.findMethod( hashed_string( "giveItem" ) );
    SW_REQUIRE_NOT_NULL( pGive );
    SW_EXPECT_TRUE( pGive->_metadata->_netRole != FunctionNetRole::Server );
}

/** @brief [RemoteCallTest] 와이어 번호는 타입마다 한 번 지은 색인으로 찾는다 — 검증 짝이 함께 들고, 타입 테이블 세대가 바뀌면 다시 짓는다. */
SW_TEST_CASE( RemoteCallTest, FunctionTableIsBuiltOncePerTypeGeneration )
{
    RemoteCallTargets targets;
    const TypeInfo&   type = *RemoteCallTestAvatar::StaticType();
    SW_REQUIRE_TRUE( targets.validateRemoteCallContract( type, FunctionNetRole::Server ) );
    SW_REQUIRE_EQUAL( targets._mapFunctionTable.size(), size_t{ 1 } );

    const uint32                            functionID = hashed_string::computeHash( "attackTarget" );
    const RemoteCallTargets::RemoteFunction attack     = targets.findFunctionByID( type, functionID );
    SW_REQUIRE_NOT_NULL( attack._pFunction );
    SW_EXPECT_EQUAL( attack._pFunction, type.findMethod( hashed_string( "attackTarget" ) ) );
    SW_EXPECT_EQUAL( attack._pValidator, type.findMethod( hashed_string( "validateAttackTarget" ) ) );
    SW_EXPECT_TRUE( targets.findFunctionByID( type, hashed_string::computeHash( "noSuchRemoteFunction" ) )._pFunction == nullptr );

    // 같은 세대면 지은 색인을 그대로 쓰고(비운 칸이 다시 차지 않는다), 세대가 다르면 다시 짓는다.
    RemoteCallTargets::FunctionTable& table = RemoteCallTargetsTestAccess::getOrCreateFunctionTable( targets, type );
    SW_EXPECT_EQUAL( table._contractGeneration, table._typeTableGeneration );
    table._mapFunction.clear();
    SW_EXPECT_TRUE( targets.findFunctionByID( type, functionID )._pFunction == nullptr );
    --table._typeTableGeneration;
    SW_EXPECT_EQUAL( targets.findFunctionByID( type, functionID )._pFunction, attack._pFunction );
    SW_EXPECT_NOT_EQUAL( table._contractGeneration, table._typeTableGeneration );
}

/** @brief [RemoteCallTest] 세션 대상(id 0)은 연결마다 하나다 — 클라이언트가 서버 번호를 몰라도 양쪽이 서로 부르고, 연결이 닫히면 지워진다. */
SW_TEST_CASE( RemoteCallTest, SessionTargetIsPerConnection )
{
    RemoteCallTestFixture fixture;
    SW_REQUIRE_TRUE( fixture.hold( fixture._server.registerSessionTarget( fixture._connectionID, *RemoteCallTestAvatar::StaticType(), &fixture._serverAvatar ) ) );
    SW_REQUIRE_TRUE( fixture.hold( fixture._client.registerTarget( RemoteCallTargets::kSessionTargetID, *RemoteCallTestAvatar::StaticType(), &fixture._clientAvatar ) ) );
    SW_EXPECT_NOT_EQUAL( 0u, fixture._client.callServer( RemoteCallTargets::kSessionTargetID, *RemoteCallTestAvatar::StaticType(), "attackTarget",
                                                         { ReflectedValue::make( int32{ 3 } ), ReflectedValue::make( int32{ 5 } ) } ) );
    SW_EXPECT_TRUE( fixture._server.callSession( fixture._connectionID, "receiveHealth", { ReflectedValue::make( int32{ 77 } ) } ) );
    fixture.pollUntilDelivered();
    SW_EXPECT_EQUAL( 3, fixture._serverAvatar._lastTargetID );
    SW_EXPECT_EQUAL( 77, fixture._clientAvatar._shownHealth );

    SW_EXPECT_LOG( "RemoteCall.ServerTargetRefused" );
    SW_EXPECT_FALSE( fixture._server.registerTarget( RemoteCallTargets::kSessionTargetID, *RemoteCallTestAvatar::StaticType(), &fixture._serverAvatar, fixture._connectionID ).isActive() );
    fixture._server.onConnectionClosed( fixture._connectionID, NetDisconnectReason::Timeout );
    SW_EXPECT_FALSE( RemoteCallServerTestAccess::hasSessionTarget( fixture._server, fixture._connectionID ) );
}

/** @brief [RemoteCallTest] 연결이 닫히면 그 연결이 주인인 대상이 지워진다(같은 슬롯의 다음 연결이 물려받지 않는다). */
SW_TEST_CASE( RemoteCallTest, ClosedConnectionDropsItsTargets )
{
    RemoteCallServer     server;
    RemoteCallTestAvatar avatar;
    Subscription         closed = server.registerTarget( 5, *RemoteCallTestAvatar::StaticType(), &avatar, 3 );
    Subscription         open   = server.registerTarget( 6, *RemoteCallTestAvatar::StaticType(), &avatar, 4 );
    SW_REQUIRE_TRUE( closed.isActive() && open.isActive() );
    server.onConnectionClosed( 3, NetDisconnectReason::Timeout );
    SW_EXPECT_FALSE( hasServerTarget( server, 5 ) );
    SW_EXPECT_TRUE( hasServerTarget( server, 6 ) );

    // 같은 번호의 다음 대상을 닫힌 연결의 옛 구독이 내리지 않는다.
    const Subscription next = server.registerTarget( 5, *RemoteCallTestAvatar::StaticType(), &avatar, 4 );
    SW_REQUIRE_TRUE( next.isActive() );
    closed.reset();
    SW_EXPECT_TRUE( hasServerTarget( server, 5 ) );
    open.reset();
    SW_EXPECT_FALSE( hasServerTarget( server, 6 ) );
}

/** @brief [RemoteCallTest] 연결이 버킷보다 많이 부르면 넘친 호출은 몸까지 가지 않고 `RateLimited` 로 거절된다 — 끊지는 않는다(감사 N-13, 언리얼 RPC DoS Detection). */
SW_TEST_CASE( RemoteCallTest, CallsOverTheRateLimitAreRejected )
{
    // 다시 차는 간격을 길게 잡아 테스트가 도는 동안 버킷이 차지 않는다.
    RemoteCallTestFixture fixture( RemoteCallServer::Desc{ 3, Duration::fromSeconds( 600 ) } );
    SW_REQUIRE_TRUE( fixture.hold( fixture._server.registerTarget( kAvatarID, *RemoteCallTestAvatar::StaticType(), &fixture._serverAvatar, fixture._connectionID ) ) );
    for ( int32 index = 0; index < 5; ++index )
    {
        SW_EXPECT_TRUE( fixture.craftFloatCall( kAvatarID, "moveStep", 1.0f, NetChannelType::Unreliable ) == NetHandleResult::Handled );
    }
    SW_EXPECT_EQUAL( uint64{ 3 }, readServerStats( fixture._server )._invokedCount );
    SW_EXPECT_EQUAL( uint64{ 2 }, readServerStats( fixture._server )._rateLimitedCount );
    SW_EXPECT_NEAR( 3.0, fixture._serverAvatar._movedDistance, 1e-4 );
    SW_EXPECT_TRUE( fixture._cluster.getServer().getConnectionState( fixture._connectionID ) == NetConnectionState::Connected );

    fixture.pollUntilDelivered();
    vector<RemoteCallRejectedBody> listNotification;
    fixture._client.pollRejections( listNotification );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listNotification.size() );
    SW_EXPECT_TRUE( listNotification[0]._error == RemoteCallError::RateLimited );
    SW_EXPECT_TRUE( listNotification[1]._error == RemoteCallError::RateLimited );
}

/** @brief [RemoteCallTest] 결함: 넘친 호출마다 신뢰 거절 알림을 돌려줘 작은 요청이 신뢰 창을 채웠다 — 거절 알림도 호출률만큼만 나가고 나머지는 센다. */
SW_TEST_CASE( RemoteCallTest, RejectionFloodIsThrottled )
{
    RemoteCallTestFixture fixture( RemoteCallServer::Desc{ 3, Duration::fromSeconds( 600 ) } );
    SW_REQUIRE_TRUE( fixture.hold( fixture._server.registerTarget( kAvatarID, *RemoteCallTestAvatar::StaticType(), &fixture._serverAvatar, fixture._connectionID ) ) );
    for ( int32 index = 0; index < 20; ++index )
    {
        SW_EXPECT_TRUE( fixture.craftFloatCall( kAvatarID, "moveStep", 1.0f, NetChannelType::Unreliable ) == NetHandleResult::Handled );
    }
    SW_EXPECT_EQUAL( uint64{ 17 }, readServerStats( fixture._server )._rejectedCount );
    SW_EXPECT_EQUAL( uint64{ 14 }, readServerStats( fixture._server )._rejectSuppressedCount );

    fixture.pollUntilDelivered();
    vector<RemoteCallRejectedBody> listNotification;
    fixture._client.pollRejections( listNotification );
    SW_EXPECT_EQUAL( size_t{ 3 }, listNotification.size() );
}

/** @brief [RemoteCallTest] 호출률 상한이 없으면 서버가 서지 않는다 — 기본값으로 대신하지 않는다. */
SW_TEST_CASE( RemoteCallTest, ServerRefusesAMissingRateLimit )
{
    NetMessageRouter router;
    RemoteCallServer server;
    SW_EXPECT_LOG( "RemoteCall.RateLimitMissing" );
    SW_EXPECT_FALSE( server.initialize( nullptr, router, RemoteCallServer::Desc{} ) );
    SW_EXPECT_LOG( "RemoteCall.RateLimitMissing" );
    SW_EXPECT_FALSE( server.initialize( nullptr, router, RemoteCallServer::Desc{ 4, Duration::zero() } ) );
}

/**
 * @brief [RemoteCallTest] `MaxCallsPerSecond` 를 적은 함수는 연결 상한 안이어도 그 함수의 상한에서 거절된다. 적지 않은 함수는 연결 상한만 받는다(계약)
 */
SW_TEST_CASE( RemoteCallTest, PerFunctionRateLimitRejectsOnlyThatFunction )
{
    RemoteCallTestFixture fixture;
    SW_REQUIRE_TRUE( fixture.hold( fixture._server.registerTarget( kAvatarID, *RemoteCallTestAvatar::StaticType(), &fixture._serverAvatar, fixture._connectionID ) ) );
    for ( int32 index = 0; index < 4; ++index )
    {
        SW_EXPECT_TRUE( fixture.craftCall( kAvatarID, "placeMarker", { 9 }, NetChannelType::Unreliable ) == NetHandleResult::Handled );
    }
    for ( int32 index = 0; index < 4; ++index )
    {
        SW_EXPECT_TRUE( fixture.craftFloatCall( kAvatarID, "moveStep", 1.0f, NetChannelType::Unreliable ) == NetHandleResult::Handled );
    }
    SW_EXPECT_EQUAL( 9, fixture._serverAvatar._lastMarkerID );
    SW_EXPECT_EQUAL( uint64{ 2 }, readServerStats( fixture._server )._rateLimitedCount ); // placeMarker 넷 가운데 둘(한꺼번에 2)
    SW_EXPECT_EQUAL( uint64{ 6 }, readServerStats( fixture._server )._invokedCount );     // placeMarker 둘 + moveStep 넷
    SW_EXPECT_NEAR( 4.0, fixture._serverAvatar._movedDistance, 1e-4 );
}

/** @brief [RemoteCallTest] 데이터에 적은 함수별 상한은 그 함수만 거절한다 — 같은 연결의 다른 함수는 연결 상한만 받고, 넘쳐도 끊지 않는다. */
SW_TEST_CASE( RemoteCallTest, DataFunctionRateRejectsOnlyThatFunction )
{
    RemoteCallServer::Desc callLimit = kRoomyCallLimit;
    callLimit._listFunctionRate.push_back( RemoteCallFunctionRate{ "RemoteCallTestAvatar", "moveStep", 2 } );
    RemoteCallTestFixture fixture( callLimit );
    SW_REQUIRE_TRUE( fixture.hold( fixture._server.registerTarget( kAvatarID, *RemoteCallTestAvatar::StaticType(), &fixture._serverAvatar, fixture._connectionID ) ) );
    for ( int32 index = 0; index < 4; ++index )
    {
        SW_EXPECT_TRUE( fixture.craftFloatCall( kAvatarID, "moveStep", 1.0f, NetChannelType::Unreliable ) == NetHandleResult::Handled );
        SW_EXPECT_TRUE( fixture.craftCall( kAvatarID, "attackTarget", { 7, 10 }, NetChannelType::ReliableOrdered ) == NetHandleResult::Handled );
    }
    SW_EXPECT_NEAR( 2.0, fixture._serverAvatar._movedDistance, 1e-4 );
    SW_EXPECT_EQUAL( 40, fixture._serverAvatar._totalPower );
    SW_EXPECT_EQUAL( uint64{ 2 }, readServerStats( fixture._server )._rateLimitedCount );
    SW_EXPECT_TRUE( fixture._cluster.getServer().getConnectionState( fixture._connectionID ) == NetConnectionState::Connected );
}

/** @brief [RemoteCallTest] 데이터의 함수별 상한이 아무것도 막지 못하는 줄(없는 형식 · 없는 함수 · 로컬 함수 · 0)이거나 원천이 둘(같은 함수 두 줄 · `MaxCallsPerSecond` 가 있는 함수)이면 서버가 서지 않는다. */
SW_TEST_CASE( RemoteCallTest, BadDataFunctionRateRefusesTheServer )
{
    const vector<vector<RemoteCallFunctionRate>> listBadList{
        { RemoteCallFunctionRate{ "RemoteCallTestNoSuchType", "moveStep", 2 } },
        { RemoteCallFunctionRate{ "RemoteCallTestAvatar", "noSuchRemoteFunction", 2 } },
        { RemoteCallFunctionRate{ "RemoteCallTestAvatar", "applyLocal", 2 } },
        { RemoteCallFunctionRate{ "RemoteCallTestAvatar", "moveStep", 0 } },
        { RemoteCallFunctionRate{ "RemoteCallTestAvatar", "placeMarker", 2 } },
        { RemoteCallFunctionRate{ "RemoteCallTestAvatar", "moveStep", 2 }, RemoteCallFunctionRate{ "RemoteCallTestAvatar", "moveStep", 3 } },
    };
    NetMessageRouter router;
    for ( const vector<RemoteCallFunctionRate>& listBad : listBadList )
    {
        RemoteCallServer       server;
        RemoteCallServer::Desc callLimit = kRoomyCallLimit;
        callLimit._listFunctionRate      = listBad;
        SW_EXPECT_LOG( "RemoteCall.FunctionRateRefused" );
        SW_EXPECT_FALSE( server.initialize( nullptr, router, callLimit ) );
    }
}

/**
 * @brief [RemoteCallTest] `Server` 가 아닌 함수에 적은 함수별 상한은 지킬 쪽이 없어 등록이 거절된다
 */
SW_TEST_CASE( RemoteCallTest, RateOnANonServerFunctionIsRefused )
{
    RemoteCallClient         client;
    RemoteCallTestClientRate target;
    SW_EXPECT_LOG( "RemoteCall.RateOnNonServerFunction" );
    SW_EXPECT_FALSE( client.registerTarget( 1, *RemoteCallTestClientRate::StaticType(), &target ).isActive() );
}

/**
 * @brief [RemoteCallTest] 대상보다 먼저 온 신뢰 호출은 버리지 않고 미룬다(라우터가 보류한다) — 비신뢰 호출은 미루지 않고, 뒤 월드의 호출은 같은 번호의 대상이 있어도 부르지 않는다
 */
SW_TEST_CASE( RemoteCallTest, ReliableCallWaitsForItsTarget )
{
    RemoteCallTestFixture fixture;
    NetMessageWriter      messageWriter;
    const auto            writeCall = [&messageWriter]( uint8 worldGeneration )
    {
        RemoteCallBody body;
        body._targetID        = kAvatarID;
        body._worldGeneration = worldGeneration;
        body._functionID      = hashed_string::computeHash( "receiveHealth" );
        body._listInteger     = { 42 };
        return messageWriter.writeMessage<NetRemoteCallMessage::Table, NetRemoteCallInvokeMessage>( body, NetChannelType::ReliableOrdered );
    };
    SW_REQUIRE_TRUE( writeCall( 0 ) );
    const vector_reference<const uint8> bytes = NetMessageWriterTestAccess::getBytes( messageWriter );
    SW_EXPECT_TRUE( NetHandleResult::NotReady == test::NetTestUtil::dispatchTo( fixture._client, 0, bytes, NetChannelType::ReliableOrdered ) );
    SW_EXPECT_LOG( "RemoteCall.ClientCallDropped" );
    SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( fixture._client, 0, bytes, NetChannelType::Unreliable ) );
    SW_REQUIRE_TRUE( fixture.hold( fixture._client.registerTarget( kAvatarID, *RemoteCallTestAvatar::StaticType(), &fixture._clientAvatar ) ) );
    SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( fixture._client, 0, bytes, NetChannelType::ReliableOrdered ) );
    SW_EXPECT_EQUAL( 42, fixture._clientAvatar._shownHealth );
    SW_REQUIRE_TRUE( writeCall( 7 ) ); // 뒤 월드의 호출이다 — 그 씬이 설 때까지 기다린다
    SW_EXPECT_TRUE( NetHandleResult::NotReady == test::NetTestUtil::dispatchTo( fixture._client, 0, NetMessageWriterTestAccess::getBytes( messageWriter ), NetChannelType::ReliableOrdered ) );
}

/**
 * @brief [RemoteCallTest] 거절 본문은 스키마 결합형이다 — 옛 형식(까닭 1 바이트) · 잘린 본문은 깨진 메시지이고 알림이 쌓이지 않는다. 온전한 거절은 쌓인다
 */
SW_TEST_CASE( RemoteCallTest, RejectedBodyRefusesOldLayoutAndTruncation )
{
    RemoteCallClient client;
    NetMessageWriter writer;
    BitWriter&       oldLayout = writer.begin( NetRemoteCallMessage::Table::getTypeOf<NetRemoteCallRejectedMessage>() );
    oldLayout.writeVarUint( 3u );
    oldLayout.writeBits( 0xFFu, 8 ); // 까닭은 열거자 범위 비트(4 개 — 2 비트)다. 남는 6 비트가 0 이 아니다
    SW_EXPECT_TRUE( NetHandleResult::Malformed == test::NetTestUtil::dispatchTo( client, 0, NetMessageWriterTestAccess::getBytes( writer ) ) );
    const uint8 arrTruncated[] = { NetRemoteCallMessage::Table::getTypeOf<NetRemoteCallRejectedMessage>() };
    SW_EXPECT_TRUE( NetHandleResult::Malformed == test::NetTestUtil::dispatchTo( client, 0, arrTruncated ) );
    vector<RemoteCallRejectedBody> listNotification;
    client.pollRejections( listNotification );
    SW_EXPECT_TRUE( listNotification.empty() );

    RemoteCallRejectedBody rejected;
    rejected._sequence = 3;
    rejected._error    = RemoteCallError::RateLimited;
    SW_REQUIRE_TRUE( ( writer.writeMessage<NetRemoteCallMessage::Table, NetRemoteCallRejectedMessage>( rejected ) ) );
    SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( client, 0, NetMessageWriterTestAccess::getBytes( writer ) ) );
    client.pollRejections( listNotification );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listNotification.size() );
    SW_EXPECT_TRUE( listNotification[0]._error == RemoteCallError::RateLimited );
}

/**
 * @brief [RemoteCallTest] 앞 씬에서 보낸 월드 대상 호출은 새 씬의 같은 번호 대상에 닿지 않는다 — 세션 대상은 씬이 바뀌어도 그대로 불린다
 */
SW_TEST_CASE( RemoteCallTest, CallFromAnEarlierWorldIsRejected )
{
    RemoteCallTestFixture fixture;
    SW_REQUIRE_TRUE( fixture.hold( fixture._server.registerTarget( kAvatarID, *RemoteCallTestAvatar::StaticType(), &fixture._serverAvatar, fixture._connectionID ) ) );
    // 클라이언트가 아직 새 세대를 모른 채 보낸다(0) — 서버는 그 사이 새 씬을 열었다.
    SW_EXPECT_NOT_EQUAL( 0u, fixture._client.callServer( kAvatarID, *RemoteCallTestAvatar::StaticType(), "attackTarget", { ReflectedValue::make( int32{ 7 } ), ReflectedValue::make( int32{ 20 } ) } ) );
    fixture._serverRouter.openWorld( fixture._cluster.getServer(), 0 );
    fixture.pollUntilDelivered();
    SW_EXPECT_EQUAL( uint64{ 0 }, readServerStats( fixture._server )._invokedCount );
    vector<RemoteCallRejectedBody> listNotification;
    fixture._client.pollRejections( listNotification );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listNotification.size() );
    SW_EXPECT_TRUE( listNotification[0]._error == RemoteCallError::UnknownTarget );

    // 지금 세대를 실은 호출은 닿는다.
    SW_EXPECT_TRUE( NetHandleResult::Handled == fixture.craftCall( kAvatarID, "attackTarget", { 7, 20 }, NetChannelType::ReliableOrdered ) );
    SW_EXPECT_EQUAL( uint64{ 1 }, readServerStats( fixture._server )._invokedCount );

    // 세션 대상은 세대를 보지 않는다 — 씬이 바뀌어도 그 연결의 것이다.
    SW_REQUIRE_TRUE( fixture.hold( fixture._server.registerSessionTarget( fixture._connectionID, *RemoteCallTestAvatar::StaticType(), &fixture._serverAvatar ) ) );
    SW_EXPECT_TRUE( NetHandleResult::Handled == fixture.craftCall( RemoteCallTargets::kSessionTargetID, "attackTarget", { 7, 20 }, NetChannelType::ReliableOrdered ) );
    SW_EXPECT_EQUAL( uint64{ 2 }, readServerStats( fixture._server )._invokedCount );
}

/**
 * @brief [RemoteCallTest] 호출 본문 — 남는 바이트 · 상한 넘는 인자 수 · 잘림 · 유한하지 않은 실수 · 깨진 글은 깨진 메시지이고, 상한에 닿은 호출은 신뢰 메시지 하나에 든다
 */
SW_TEST_CASE( RemoteCallTest, CallBodyIsStrict )
{
    using Call = NetRemoteCallMessage::Table::MessageOf<NetRemoteCallInvokeMessage>;
    test::NetBodyTestUtil::expectStrict<Call>( RemoteCallBody{} );

    RemoteCallBody full;
    full._sequence        = 7;
    full._targetID        = kAvatarID;
    full._functionID      = 0xFFFFFFFFu;
    full._worldGeneration = 255;
    full._listInteger     = { std::numeric_limits<int64>::min(), std::numeric_limits<int64>::max() };
    full._listUnsigned    = { std::numeric_limits<uint64>::max() };
    full._listNumber      = { -0.5 };
    RemoteCallText text;
    text._text = "가 나";
    full._listText.push_back( text );
    test::NetBodyTestUtil::expectStrict<Call>( full );

    RemoteCallBody longest;
    text._text.assign( static_cast<size_t>( NetRemoteCallMessage::kMaxArgumentBytes ), 'a' );
    longest._listText.assign( static_cast<size_t>( NetRemoteCallMessage::kMaxArgumentCount ), text );
    SW_EXPECT_TRUE( test::NetBodyTestUtil::write<Call>( longest ).size() <= static_cast<size_t>( NetConnection::kMaxReliableMessageSize ) );

    RemoteCallBody tooMany;
    tooMany._listInteger.assign( static_cast<size_t>( NetRemoteCallMessage::kMaxArgumentCount ) + 1, 0 );
    RemoteCallBody tooLong = longest;
    tooLong._listText[0]._text.push_back( 'a' );
    RemoteCallBody notFinite;
    notFinite._listNumber = { std::numeric_limits<float64>::infinity() };
    SW_EXPECT_LOG( "Net.MessageBodyOutOfRange" );
    test::NetBodyTestUtil::expectWriteRefused<Call>( tooMany );
    test::NetBodyTestUtil::expectWriteRefused<Call>( tooLong );
    test::NetBodyTestUtil::expectWriteRefused<Call>( notFinite );

    // 쓰는 쪽이 막는 값도 받는 쪽이 따로 막는다 — 바이트를 손으로 고쳐 보낸다.
    BitWriter hugeCount;
    hugeCount.writeVarUint( 1u );
    hugeCount.writeVarUint( kAvatarID );
    hugeCount.writeVarUint( 0u ); // 함수 번호
    hugeCount.writeBits( 0, 8 );  // 월드 세대
    hugeCount.writeBits( 17, 5 ); // 정수 인자 수 — 칸 폭 16
    for ( int32 index = 0; index < 17; ++index )
    {
        hugeCount.writeVarInt( 0 );
    }
    hugeCount.writeBits( 0, 15 ); // 나머지 목록이 비었다
    test::NetBodyTestUtil::expectReadRefused<Call>( hugeCount );
    BitWriter brokenText;
    brokenText.writeVarUint( 1u );
    brokenText.writeVarUint( kAvatarID );
    brokenText.writeVarUint( 0u );
    brokenText.writeBits( 0, 8 );
    brokenText.writeBits( 0, 15 );   // 정수 · 부호 없는 · 실수 목록이 비었다
    brokenText.writeBits( 1, 5 );    // 글 하나
    brokenText.writeBits( 1, 11 );   // 길이 1(칸 폭 1024 — 11 비트)
    brokenText.writeBits( 0xFF, 8 ); // UTF-8 이 아닌 바이트
    test::NetBodyTestUtil::expectReadRefused<Call>( brokenText );
}

/** @brief [RemoteCallTest] 인자 수 · 글 길이의 상한은 설정이다 — 넘는 호출은 보내지 않고, 손으로 보낸 것은 서버가 깨진 메시지로 보며, 올리면 같은 호출이 닿는다 */
SW_TEST_CASE( RemoteCallTest, ArgumentLimitsFollowTheSettings )
{
    RemoteCallTestFixture fixture;
    SW_REQUIRE_TRUE( fixture.hold( fixture._server.registerTarget( kAvatarID, *RemoteCallTestAvatar::StaticType(), &fixture._serverAvatar, fixture._connectionID ) ) );
    const auto call = [&fixture]( const string& text )
    {
        return fixture._client.callServer( kAvatarID, *RemoteCallTestAvatar::StaticType(), "recordArguments",
                                           { ReflectedValue::make( uint64{ 1 } ), ReflectedValue::make( 0.5 ), ReflectedValue::makeText( text ), ReflectedValue::make( true ),
                                             ReflectedValue::make( RemoteCallTestMode::Loud ) } );
    };
    const auto craft = [&fixture]( const string& text )
    {
        RemoteCallBody body;
        body._listInteger  = { 1, 1 };
        body._listUnsigned = { 1 };
        body._listNumber   = { 0.5 };
        body._listText     = { RemoteCallText{ text } };
        return fixture.craftCallWith( kAvatarID, "recordArguments", body, NetChannelType::ReliableOrdered );
    };
    const string longText( 300, 'a' ); // 초기값 256 을 넘는다
    SW_EXPECT_LOG( "RemoteCall.ServerCallRefused" );
    SW_EXPECT_EQUAL( 0u, call( longText ) );
    SW_EXPECT_TRUE( craft( longText ) == NetHandleResult::Malformed );
    {
        const test::ScopedNetStateLimit textLimit{ 300, &NetLimitSettings::_maxCallTextBytes };
        SW_EXPECT_TRUE( craft( longText ) == NetHandleResult::Handled );
        SW_EXPECT_EQUAL( longText, fixture._serverAvatar._lastText );
        SW_EXPECT_NOT_EQUAL( 0u, call( longText ) );
    }
    const test::ScopedNetStateLimit countLimit{ 4, &NetLimitSettings::_maxCallArguments }; // 이 함수의 인자는 다섯이다
    SW_EXPECT_EQUAL( 0u, call( "a" ) );
    SW_EXPECT_TRUE( craft( "a" ) == NetHandleResult::Malformed );
}

SW_TEST_FILE_END()

#include "TestRemoteCall.cpp.gen.inl"
