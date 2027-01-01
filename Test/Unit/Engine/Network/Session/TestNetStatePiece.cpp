#include "pch.h"

#define SW_TEST_INTERNAL // 상태 상한 가드(`ScopedNetStateLimit`)가 넷 세션의 상한을 직접 바꾼다

#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Network/Session/NetStateDelta.h"
#include "Engine/Network/Session/NetStatePiece.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/ScopedNetStateLimit.h"

#include <utility>

SW_TEST_FILE_BEGIN( TestNetStatePiece )

// 콘텐츠와 함께 커지는 상태의 나눠 보내기 — 신뢰 메시지 하나를 넘는 왕복, 창이 차면 잇기, 같은 열쇠 대신하기, 깨진 조각 · 상한 거절(nogpu).

using namespace sw;

namespace
{
    struct NetStatePieceTestUtil
    {
        static shared_ptr<const vector<uint8>> makeState( size_t byteCount, uint8 seed )
        {
            vector<uint8> bytes( byteCount );
            for ( size_t index = 0; index < byteCount; ++index )
            {
                bytes[index] = static_cast<uint8>( index * 31 + seed );
            }
            return make_shared<const vector<uint8>>( std::move( bytes ) );
        }

        static NetStatePiece makePiece( uint32 stateBytes, uint32 offset, size_t pieceBytes )
        {
            NetStatePiece piece;
            piece._stateBytes = stateBytes;
            piece._offset     = offset;
            piece._bytes.resize( pieceBytes );
            return piece;
        }
    };
} // namespace

/** @brief [NetStatePieceTest] 신뢰 메시지 하나(64 KB)를 넘는 상태와 빈 상태가 조각으로 가서 그대로 모인다 */
SW_TEST_CASE( NetStatePieceTest, StatesPastOneMessageRoundTrip )
{
    const size_t pieceLimit = static_cast<size_t>( NetStateDelta::getMaxStateBytes() );
    for ( const size_t byteCount : { size_t{ 0 }, size_t{ 1 }, pieceLimit, pieceLimit + 1, size_t{ 300000 } } )
    {
        const shared_ptr<const vector<uint8>> pState = NetStatePieceTestUtil::makeState( byteCount, 3 );
        NetStateSendQueue                     queue;
        SW_REQUIRE_TRUE( queue.tryPush( 1, 0, pState ) );
        NetStateAssembly assembly;
        vector<uint8>    received{ 9 };
        size_t           pieceCount = 0;
        size_t           takenCount = 0;
        queue.flush( [&]( int32 /*connectionID*/, uint64 /*key*/, NetStatePiece&& piece )
        {
            ++pieceCount;
            SW_EXPECT_TRUE( piece._bytes.size() <= pieceLimit );
            SW_EXPECT_TRUE( assembly.tryAppend( piece ) );
            takenCount += assembly.tryTake( received ) ? 1u : 0u;
            return true;
        } );
        SW_EXPECT_EQUAL( byteCount == 0 ? size_t{ 1 } : ( byteCount + pieceLimit - 1 ) / pieceLimit, pieceCount );
        SW_EXPECT_EQUAL( size_t{ 1 }, takenCount );
        SW_EXPECT_TRUE( received == *pState );
        SW_EXPECT_FALSE( queue.isPending( 1 ) );
    }
}

/** @brief [NetStatePieceTest] 창이 찬 연결은 다음 번에 같은 조각부터 잇고, 그동안 다른 연결은 끝까지 받는다 */
SW_TEST_CASE( NetStatePieceTest, BlockedConnectionResumesWithoutHoldingOthers )
{
    const test::ScopedNetStateLimit       limit{ 1024 };
    const shared_ptr<const vector<uint8>> pState = NetStatePieceTestUtil::makeState( 5000, 1 );
    NetStateSendQueue                     queue;
    SW_REQUIRE_TRUE( queue.tryPush( 1, 0, pState ) );
    SW_REQUIRE_TRUE( queue.tryPush( 2, 0, pState ) );
    NetStateAssembly arrAssembly[3];
    vector<uint8>    arrReceived[3];
    int32            firstConnectionRoom = 2; // 연결 1 의 창에 남은 조각 수
    const auto       send                = [&]( int32 connectionID, uint64 /*key*/, NetStatePiece&& piece )
    {
        if ( connectionID == 1 && firstConnectionRoom-- <= 0 )
            return false;
        SW_EXPECT_TRUE( arrAssembly[connectionID].tryAppend( piece ) );
        (void)arrAssembly[connectionID].tryTake( arrReceived[connectionID] );
        return true;
    };
    queue.flush( send );
    SW_EXPECT_TRUE( queue.isPending( 1 ) && queue.isPending( 1, 0 ) );
    SW_EXPECT_FALSE( queue.isPending( 1, 7 ) ); // 다른 열쇠
    SW_EXPECT_TRUE( arrReceived[1].empty() );
    SW_EXPECT_FALSE( queue.isPending( 2 ) );
    SW_EXPECT_TRUE( arrReceived[2] == *pState );

    firstConnectionRoom = 8;
    queue.flush( send );
    SW_EXPECT_FALSE( queue.isPending( 1 ) );
    SW_EXPECT_TRUE( arrReceived[1] == *pState );

    SW_REQUIRE_TRUE( queue.tryPush( 1, 0, pState ) );
    queue.remove( 1 ); // 떠난 연결
    SW_EXPECT_FALSE( queue.isPending( 1 ) );
}

/** @brief [NetStatePieceTest] 시작하지 않은 상태는 같은 열쇠의 새 상태가 대신하고, 보내기 시작한 상태는 끝까지 간 뒤 새 상태가 간다 */
SW_TEST_CASE( NetStatePieceTest, NewerStateReplacesOnlyAnUnstartedOne )
{
    const test::ScopedNetStateLimit       limit{ 1024 };
    const shared_ptr<const vector<uint8>> pOld = NetStatePieceTestUtil::makeState( 3000, 1 );
    const shared_ptr<const vector<uint8>> pMid = NetStatePieceTestUtil::makeState( 3000, 2 );
    const shared_ptr<const vector<uint8>> pNew = NetStatePieceTestUtil::makeState( 3000, 3 );
    NetStateSendQueue                     queue;
    NetStateAssembly                      assembly;
    vector<vector<uint8>>                 listReceived;
    int32                                 room = 1;
    const auto                            send = [&]( int32 /*connectionID*/, uint64 /*key*/, NetStatePiece&& piece )
    {
        if ( room-- <= 0 )
            return false;
        SW_EXPECT_TRUE( assembly.tryAppend( piece ) );
        vector<uint8> bytes;
        if ( assembly.tryTake( bytes ) )
            listReceived.push_back( std::move( bytes ) );
        return true;
    };
    SW_REQUIRE_TRUE( queue.tryPush( 1, 5, pOld ) );
    queue.flush( send ); // 첫 조각만 나갔다
    SW_REQUIRE_TRUE( queue.tryPush( 1, 5, pMid ) );
    SW_REQUIRE_TRUE( queue.tryPush( 1, 5, pNew ) );
    room = 100;
    queue.flush( send );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listReceived.size() );
    SW_EXPECT_TRUE( listReceived[0] == *pOld );
    SW_EXPECT_TRUE( listReceived[1] == *pNew );
}

/** @brief [NetStatePieceTest] 이어지지 않거나 전체를 넘거나 나아가지 않거나 상한을 넘는 조각은 깨진 것이고, 모으던 것도 버린다 */
SW_TEST_CASE( NetStatePieceTest, BrokenPiecesAreRefused )
{
    using Util            = NetStatePieceTestUtil;
    const uint32 maxBytes = static_cast<uint32>( NetStateDelta::getMaxSplitStateBytes() );
    vector<uint8> bytes;

    NetStateAssembly assembly;
    SW_EXPECT_FALSE( assembly.tryAppend( Util::makePiece( 20, 10, 10 ) ) ); // 시작이 없다
    SW_EXPECT_FALSE( assembly.tryAppend( Util::makePiece( 10, 0, 11 ) ) );  // 전체를 넘는다
    SW_EXPECT_FALSE( assembly.tryAppend( Util::makePiece( 10, 0, 0 ) ) );   // 나아가지 않는다
    SW_EXPECT_FALSE( assembly.tryAppend( Util::makePiece( maxBytes + 1, 0, 10 ) ) );
    SW_EXPECT_TRUE( assembly.tryAppend( Util::makePiece( maxBytes, 0, 10 ) ) );
    SW_EXPECT_FALSE( assembly.tryAppend( Util::makePiece( maxBytes, 11, 10 ) ) ); // 한 바이트를 건너뛴다
    SW_EXPECT_FALSE( assembly.tryAppend( Util::makePiece( maxBytes, 10, 10 ) ) ); // 모으던 것은 버렸다

    SW_EXPECT_TRUE( assembly.tryAppend( Util::makePiece( 20, 0, 10 ) ) );
    SW_EXPECT_FALSE( assembly.tryTake( bytes ) );
    SW_EXPECT_FALSE( assembly.tryAppend( Util::makePiece( 21, 10, 11 ) ) ); // 전체 크기가 바뀌었다
}

/** @brief [NetStatePieceTest] 방어 상한을 넘는 상태는 보내는 쪽이 오류를 남기고 넣지 않는다 — 상한은 설정이라 올리면 나간다 */
SW_TEST_CASE( NetStatePieceTest, StateOverTheConfiguredLimitIsRefusedLoudly )
{
    SW_EXPECT_LOG( "NetState.SplitStateTooLarge" );
    constexpr int32                       kLimitBytes = NetLimitSettings::kMinSplitStateLimit;
    test::ScopedNetStateLimit             limit{ kLimitBytes, &NetLimitSettings::_maxSplitStateBytes };
    const shared_ptr<const vector<uint8>> pState = NetStatePieceTestUtil::makeState( static_cast<size_t>( kLimitBytes ) + 1, 1 );
    NetStateSendQueue                     queue;
    SW_EXPECT_FALSE( queue.tryPush( 1, 0, pState ) );
    SW_EXPECT_FALSE( queue.isPending( 1 ) );
    limit.set( kLimitBytes * 2 );
    SW_EXPECT_TRUE( queue.tryPush( 1, 0, pState ) );
    SW_EXPECT_TRUE( queue.isPending( 1 ) );
}

SW_TEST_FILE_END()
