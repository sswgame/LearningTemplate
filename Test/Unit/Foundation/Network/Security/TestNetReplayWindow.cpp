#include "pch.h"

#include "Core/Container/vector.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Security/NetPacketSealer.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/Security/FakeNetSecurityProvider.h"
#include "Unit/Foundation/Network/Security/NetReplayWindowTestAccess.h"

SW_TEST_FILE_BEGIN( TestNetReplayWindow )

// 재전송 방지 창 — 처음 보는 번호 · 창 안의 뒤바뀐 순서는 받고, 본 번호 · 창보다 옛 번호는 거절. 창을 넘어 뛰면 옛 칸이 비워진다.
// 세션 키 유도 — HKDF 에 넘기는 소금 · 정보의 바이트 배치와 출력 나누기, nonce = IV XOR 패킷 번호. 암호 구현(OpenSSL)은 GameFramework 라 HKDF 는 입력을 적는 가짜 제공자(`FakeNetSecurityProvider`)로 본다.

using namespace sw;

SW_TEST_CASE( NetReplayWindowTest, AcceptsNewAndReorderedRejectsSeenAndStale )
{
    NetReplayWindow window;
    SW_EXPECT_TRUE( window.isAcceptable( 0 ) );
    window.markReceived( 0 );
    SW_EXPECT_FALSE( window.isAcceptable( 0 ) ); // 같은 번호 두 번
    window.markReceived( 5 );
    SW_EXPECT_TRUE( window.isAcceptable( 3 ) ); // 창 안의 늦게 온 번호
    window.markReceived( 3 );
    SW_EXPECT_FALSE( window.isAcceptable( 3 ) );
    SW_EXPECT_TRUE( window.isAcceptable( 4 ) );

    window.markReceived( 2000 );
    SW_EXPECT_FALSE( window.isAcceptable( 2000 - NetReplayWindow::kWindowSize ) ); // 창 밖 — 받았는지 모르니 거절
    // 창 밖의 이 번호가 앉는 칸(975)은 비어 있다 — 칸만 보면 "처음 보는 번호" 로 받아 버린다. 창 너비 검사가 거절한다.
    SW_EXPECT_FALSE( window.isAcceptable( 2000 - NetReplayWindow::kWindowSize - 1 ) );
    SW_EXPECT_TRUE( window.isAcceptable( 2000 - NetReplayWindow::kWindowSize + 1 ) );
    SW_EXPECT_EQUAL( static_cast<uint64>( 2000 ), NetReplayWindowTestAccess::getHighest( window ) );

    // 창 너비보다 크게 뛰면 모두 비운다.
    window.markReceived( 1000000 );
    SW_EXPECT_TRUE( window.isAcceptable( 1000000 - 1 ) );
    SW_EXPECT_FALSE( window.isAcceptable( 1000000 ) );

    window.reset();
    SW_EXPECT_FALSE( NetReplayWindowTestAccess::hasReceived( window ) );
    SW_EXPECT_TRUE( window.isAcceptable( 0 ) );
}

SW_TEST_CASE( NetReplayWindowTest, AdvancingClearsSlotsOfOldNumbers )
{
    // 창 너비보다 작게 앞으로 가면 새로 창에 들어오는 번호가 옛 번호와 같은 칸에 앉는다 — 그 칸을 비우지 않으면 처음 보는 번호를 "본 번호" 로 거절한다.
    NetReplayWindow window;
    window.markReceived( 5 );
    window.markReceived( 1000 );
    SW_EXPECT_TRUE( window.isAcceptable( 5 + NetReplayWindow::kWindowSize ) ); // 창보다 앞 — 늘 받는다
    window.markReceived( 1100 );
    // 1029 는 5 가 쓰던 칸(5 % 1024)에 앉고 창(77..1100) 안이다 — 처음 보는 번호다.
    SW_EXPECT_TRUE( window.isAcceptable( 5 + NetReplayWindow::kWindowSize ) );
    SW_EXPECT_FALSE( window.isAcceptable( 1000 ) );
}

// 번호를 1 씩 도는 루프가 `number <= packetNumber` 꼴이면 2^64-2 뒤 2^64-1 에서 number 가 0 으로 감겨 끝나지 않았다 — 상대가 정한 번호 둘로 수신 스레드가 멈춘다.
SW_TEST_CASE( NetReplayWindowTest, AdvancingToTheLastNumberTerminatesAndKeepsTheWindow )
{
    static constexpr uint64 kLast = ~0ull;
    NetReplayWindow         window;
    window.markReceived( kLast - 2 );
    window.markReceived( kLast - 1 );
    SW_REQUIRE_TRUE( window.isAcceptable( kLast ) );
    window.markReceived( kLast ); // 고치기 전에는 여기서 끝나지 않았다
    SW_EXPECT_EQUAL( kLast, NetReplayWindowTestAccess::getHighest( window ) );
    SW_EXPECT_FALSE( window.isAcceptable( kLast ) );     // 중복
    SW_EXPECT_FALSE( window.isAcceptable( kLast - 1 ) ); // 앞서 받은 번호는 그대로 표시돼 있다
    SW_EXPECT_FALSE( window.isAcceptable( kLast - 2 ) );
    SW_EXPECT_TRUE( window.isAcceptable( kLast - 3 ) );                             // 창 안의 처음 보는 번호
    SW_EXPECT_FALSE( window.isAcceptable( kLast - NetReplayWindow::kWindowSize ) ); // 창 밖
}

// 창 너비 이상 뛰면 비트맵을 한 번에 비우고(O(1)), 창 안의 작은 점프는 점프만큼만 민다.
SW_TEST_CASE( NetReplayWindowTest, HugeJumpResetsAndSmallJumpShiftsOnlyTheGap )
{
    NetReplayWindow window;
    window.markReceived( 10 );
    window.markReceived( 12 );
    const uint64 jumpedNumber = 12 + ( 1ull << 40 );
    window.markReceived( jumpedNumber );
    SW_EXPECT_EQUAL( jumpedNumber, NetReplayWindowTestAccess::getHighest( window ) );
    SW_EXPECT_TRUE( window.isAcceptable( jumpedNumber - 1 ) );
    SW_EXPECT_FALSE( window.isAcceptable( jumpedNumber ) );
    SW_EXPECT_FALSE( window.isAcceptable( 12 ) ); // 창 밖 옛 번호

    window.markReceived( jumpedNumber + 3 ); // 작은 점프 — 앞서 받은 jumpedNumber 는 표시가 남는다
    SW_EXPECT_FALSE( window.isAcceptable( jumpedNumber ) );
    SW_EXPECT_TRUE( window.isAcceptable( jumpedNumber + 1 ) );
    SW_EXPECT_TRUE( window.isAcceptable( jumpedNumber + 2 ) );
    SW_EXPECT_FALSE( window.isAcceptable( jumpedNumber + 3 ) );
}

SW_TEST_CASE( NetReplayWindowTest, NonceIsIvXorBigEndianPacketNumber )
{
    uint8 arrIv[NetSecurityConstant::kAEADNonceSize];
    for ( int32 index = 0; index < NetSecurityConstant::kAEADNonceSize; ++index )
    {
        arrIv[index] = static_cast<uint8>( 0xA0 + index );
    }
    uint8 arrNonce[NetSecurityConstant::kAEADNonceSize];
    NetSessionKeys::makeNonce( arrIv, 0x0102ull, arrNonce );
    SW_EXPECT_EQUAL( arrIv[0], arrNonce[0] );
    SW_EXPECT_EQUAL( arrIv[9], arrNonce[9] );
    SW_EXPECT_EQUAL( static_cast<uint8>( arrIv[10] ^ 0x01 ), arrNonce[10] );
    SW_EXPECT_EQUAL( static_cast<uint8>( arrIv[11] ^ 0x02 ), arrNonce[11] );
    uint8 arrOther[NetSecurityConstant::kAEADNonceSize];
    NetSessionKeys::makeNonce( arrIv, 0x0103ull, arrOther );
    SW_EXPECT_TRUE( arrOther[11] != arrNonce[11] ); // 번호마다 nonce 가 다르다
}

SW_TEST_CASE( NetReplayWindowTest, SessionKeysBindSaltsProtocolAndSessionSecret )
{
    test::FakeNetSecurityProvider provider;
    provider._bDeriveOk = SW_TRUE;
    uint8 arrShared[NetSecurityConstant::kX25519KeySize];
    for ( int32 index = 0; index < NetSecurityConstant::kX25519KeySize; ++index )
    {
        arrShared[index] = static_cast<uint8>( 0x40 + index );
    }
    NetSessionKeys keys;
    SW_REQUIRE_TRUE( NetSessionKeys::tryComputeSessionKeys( provider, arrShared, nullptr, 0x1122334455667788ull, 0x0102030405060708ull, 0xAABBCCDDu, keys ) );

    SW_EXPECT_EQUAL( NetSecurityConstant::kX25519KeySize, static_cast<int32>( provider._lastDeriveSecret.size() ) );
    SW_EXPECT_TRUE( Memory::compare( provider._lastDeriveSecret.data(), arrShared, sizeof( arrShared ) ) == 0 );
    // 세션 비밀이 없으면 소금은 0 32 바이트.
    SW_EXPECT_TRUE( provider._lastDeriveSalt == vector<uint8>( NetSecurityConstant::kSHA256Size, 0 ) );
    // 정보 = "sw-net-v1" ‖ 클라이언트 소금(LE 8) ‖ 서버 소금(LE 8) ‖ 프로토콜 id(LE 4).
    const vector<uint8> expectedInfo = { 's', 'w', '-', 'n', 'e', 't', '-', 'v', '1', 0x88, 0x77, 0x66, 0x55, 0x44, 0x33,
                                         0x22, 0x11, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0xDD, 0xCC, 0xBB, 0xAA };
    SW_EXPECT_TRUE( provider._lastDeriveInfo == expectedInfo );
    // 출력 88 바이트 = 클라이언트→서버 키 32 · IV 12 · 서버→클라이언트 키 32 · IV 12 순.
    static constexpr size_t kKeySize = static_cast<size_t>( NetSecurityConstant::kAEADKeySize );
    static constexpr size_t kIvSize  = static_cast<size_t>( NetSecurityConstant::kAEADNonceSize );
    uint8                   arrExpected[2 * ( kKeySize + kIvSize )];
    test::FakeNetSecurityProvider::deriveFakeKey( provider._lastDeriveSecret.data(), static_cast<int32>( provider._lastDeriveSecret.size() ), provider._lastDeriveSalt.data(),
                                                  static_cast<int32>( provider._lastDeriveSalt.size() ), provider._lastDeriveInfo.data(),
                                                  static_cast<int32>( provider._lastDeriveInfo.size() ), arrExpected, static_cast<int32>( sizeof( arrExpected ) ) );
    SW_EXPECT_TRUE( Memory::compare( keys._clientToServer._arrKey, arrExpected, kKeySize ) == 0 );
    SW_EXPECT_TRUE( Memory::compare( keys._clientToServer._arrIv, arrExpected + kKeySize, kIvSize ) == 0 );
    SW_EXPECT_TRUE( Memory::compare( keys._serverToClient._arrKey, arrExpected + kKeySize + kIvSize, kKeySize ) == 0 );
    SW_EXPECT_TRUE( Memory::compare( keys._serverToClient._arrIv, arrExpected + 2 * kKeySize + kIvSize, kIvSize ) == 0 );

    // 세션 비밀이 있으면 그것이 소금이다 — 비밀을 모르는 중간자는 같은 키를 못 만든다.
    NetSessionSecret secret;
    for ( int32 index = 0; index < NetSecurityConstant::kSHA256Size; ++index )
    {
        secret._arrByte[index] = static_cast<uint8>( 0xF0 ^ index );
    }
    SW_REQUIRE_TRUE( NetSessionKeys::tryComputeSessionKeys( provider, arrShared, &secret, 1, 2, 3, keys ) );
    SW_EXPECT_TRUE( Memory::compare( provider._lastDeriveSalt.data(), secret._arrByte, sizeof( secret._arrByte ) ) == 0 );

    keys.secureZero();
    SW_EXPECT_EQUAL( 0, static_cast<int32>( keys._serverToClient._arrIv[NetSecurityConstant::kAEADNonceSize - 1] ) );

    uint8 arrProofKey[NetSecurityConstant::kAEADKeySize];
    SW_REQUIRE_TRUE( NetSessionKeys::tryComputeProofKey( provider, secret, arrProofKey ) );
    SW_EXPECT_TRUE( provider._lastDeriveSalt.empty() );
    SW_EXPECT_TRUE( provider._lastDeriveInfo == vector<uint8>( { 's', 'w', '-', 'n', 'e', 't', '-', 'p', 'r', 'o', 'o', 'f', '-', 'v', '1' } ) );
}

// 접속 증명 태그는 PRF(HKDF, info = 라벨 ‖ 전사)다 — 고정 nonce AEAD 로 봉인하면 같은 비밀로 태그가 두 번 나갈 때 인증 키가 복원되어 위조할 수 있었다(감사 N-1).
// 전사(솔트 둘 · 공개 키 · 토큰)가 info 에 그대로 들어가고, 검증은 같은 값을 다시 만들어 상수 시간으로 견준다.
SW_TEST_CASE( NetSessionKeysTest, ConnectProofIsPRFOverTheTranscript )
{
    test::FakeNetSecurityProvider provider;
    provider._bDeriveOk = SW_TRUE;
    NetSessionSecret secret;
    uint8            arrPublicKey[NetSecurityConstant::kX25519KeySize]{};
    arrPublicKey[0]        = 0x5A;
    const uint8 arrToken[] = { 1, 2, 3 };
    uint8       arrTag[NetSecurityConstant::kAEADTagSize]{};
    SW_REQUIRE_TRUE( NetPacketSealer::tryComputeProofTag( provider, secret, 0x1111u, 0x2222u, arrPublicKey, arrToken, 3, arrTag ) );
    static constexpr char kLabel[] = "sw.net.connect-proof.v2";
    SW_REQUIRE_EQUAL( sizeof( kLabel ) + 16u + sizeof( arrPublicKey ) + sizeof( arrToken ), provider._lastDeriveInfo.size() );
    SW_EXPECT_TRUE( Memory::compare( provider._lastDeriveInfo.data(), kLabel, sizeof( kLabel ) ) == 0 );
    SW_EXPECT_EQUAL( 0x22, static_cast<int32>( provider._lastDeriveInfo[sizeof( kLabel ) + 8] ) ); // 서버 솔트(리틀 엔디언)
    SW_EXPECT_TRUE( NetPacketSealer::isProofTagValid( provider, secret, 0x1111u, 0x2222u, arrPublicKey, arrToken, 3, arrTag ) );
    arrTag[0] ^= 0xFF;
    SW_EXPECT_FALSE( NetPacketSealer::isProofTagValid( provider, secret, 0x1111u, 0x2222u, arrPublicKey, arrToken, 3, arrTag ) );
}

SW_TEST_FILE_END()
