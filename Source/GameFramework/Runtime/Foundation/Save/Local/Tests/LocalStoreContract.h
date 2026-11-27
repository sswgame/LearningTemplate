/**
 * @file LocalStoreContract.h
 * @brief `ILocalStore` 계약 테스트 — 메모리 · 파일(그리고 키트의 SQLite) 저장소가 같은 케이스를 같은 결과로 통과해야 합니다.
 * @details 픽스처는 `ILocalStore& getStore()` · `ILocalStoreBackend& getStorage()`(바닥 — 저장소가 쉬는 동안 봉투를 직접 고친다) ·
 *          `LocalStoreTestKey& getKey()`(봉인 키, 바꾸면 WrongKey) · `void restart()`(앞을 내리고 같은 데이터로 다시 켠 게임)를 준다.
 *          봉인 케이스는 OpenSSL 암호 제공자를 픽스처가 가진다. 스위트 파일이 아니다 — 저장소마다 `SW_LOCAL_STORE_CONTRACT_SUITE` 한 줄을 둔다.
 */
#pragma once
#include "Core/Compression/CompressionCodecRegistrySubsystem.h"
#include "Core/Compression/ICompressionCodec.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/TestFramework/TestCaseRegistration.h"
#include "Core/TestFramework/TestWait.h"

#include "GameFramework/Runtime/Foundation/Save/Local/ILocalStore.h"
#include "GameFramework/Runtime/Foundation/Save/Local/ILocalStoreBackend.h"
#include "GameFramework/Runtime/Foundation/Save/Local/LocalSealContext.h"
#include "GameFramework/Runtime/Online/Security/OpenSSL/OpenSSLNetSecurityProvider.h"

#include <algorithm>
#include <cstring>

namespace sw::test
{
    /** @brief 테스트의 봉인 키 — 바이트 하나로 키 전체를 채운다(바꾸면 다른 장치). */
    class LocalStoreTestKey final : public ILocalStoreKeyProvider
    {
    public:
        uint8 _fillByte{ 0x5A };
        bool  getSealKey( uint8 ( &outKey )[kKeySize] ) override
        {
            std::memset( outKey, _fillByte, kKeySize );
            return true;
        }
    };

    /** @brief 픽스처가 가지는 봉인 문맥 재료(암호 제공자 + 키)입니다. 저장소보다 먼저 선언해 오래 살게 합니다. */
    struct LocalStoreSealParts
    {
        OpenSSLNetSecurityProvider _provider{};
        LocalStoreTestKey          _key{};

        LocalSealContext makeSealContext()
        {
            LocalSealContext context;
            context._pSecurityProvider = &_provider;
            context._pKeyProvider      = &_key;
            return context;
        }
    };
} // namespace sw::test

namespace sw::test
{
    /** @brief 계약 케이스 몸들입니다(테스트 스레드). */
    struct LocalStoreContract
    {
        static vector<uint8> makeText( const utf8* pText )
        {
            const string_view text{ pText };
            return vector<uint8>( reinterpret_cast<const uint8*>( text.data() ), reinterpret_cast<const uint8*>( text.data() ) + text.size() );
        }

        /** @brief 요청 id 의 완료를 기다립니다(10 초 상한). 받았으면 true. */
        static bool waitCompletion( ILocalStore& store, uint64 requestID, LocalStoreCompletion& outCompletion )
        {
            vector<LocalStoreCompletion> listCompletion;
            return waitUntil( [&]()
            {
                listCompletion.clear();
                (void)store.pollCompletions( listCompletion );
                for ( LocalStoreCompletion& completion : listCompletion )
                {
                    if ( completion._requestID != requestID )
                        continue;
                    outCompletion = std::move( completion );
                    return true;
                }
                return false;
            } );
        }

        static LocalStoreResult write( ILocalStore& store, const utf8* pSlot, const vector<uint8>& bytes, const LocalStoreWriteOptions& options = LocalStoreWriteOptions{} )
        {
            LocalStoreCompletion completion;
            if ( waitCompletion( store, store.submitWrite( pSlot, bytes, options ), completion ) == false )
                return LocalStoreResult::IOError;
            return completion._result;
        }

        static LocalStoreCompletion read( ILocalStore& store, const utf8* pSlot, LocalStoreSeal seal = LocalStoreSeal::None )
        {
            LocalStoreCompletion completion;
            if ( waitCompletion( store, store.submitRead( pSlot, seal ), completion ) == false )
                completion._result = LocalStoreResult::IOError;
            return completion;
        }

        template <typename FixtureType>
        static void runWriteReadOverwriteErase( FixtureType& fixture )
        {
            ILocalStore&           store = fixture.getStore();
            LocalStoreWriteOptions options;
            options._formatVersion = 7;
            SW_EXPECT_TRUE( write( store, "save/slot0", makeText( "first" ), options ) == LocalStoreResult::Ok );
            LocalStoreCompletion completion = read( store, "save/slot0" );
            SW_EXPECT_TRUE( completion._result == LocalStoreResult::Ok );
            SW_EXPECT_TRUE( completion._bytes == makeText( "first" ) );
            SW_EXPECT_EQUAL( uint32( 7 ), completion._formatVersion );
            SW_EXPECT_TRUE( read( store, "save/missing" )._result == LocalStoreResult::NotFound );

            SW_EXPECT_TRUE( write( store, "save/slot0", makeText( "second, longer" ) ) == LocalStoreResult::Ok );
            SW_EXPECT_TRUE( read( store, "save/slot0" )._bytes == makeText( "second, longer" ) );
            SW_EXPECT_TRUE( write( store, "empty", vector<uint8>{} ) == LocalStoreResult::Ok ); // 빈 몸도 슬롯이다
            SW_EXPECT_TRUE( read( store, "empty" )._bytes.empty() );

            LocalStoreCompletion erased;
            SW_REQUIRE_TRUE( waitCompletion( store, store.submitErase( "save/slot0" ), erased ) );
            SW_EXPECT_TRUE( erased._result == LocalStoreResult::Ok );
            SW_REQUIRE_TRUE( waitCompletion( store, store.submitErase( "save/slot0" ), erased ) );
            SW_EXPECT_TRUE( erased._result == LocalStoreResult::NotFound );
            SW_EXPECT_TRUE( read( store, "save/slot0" )._result == LocalStoreResult::NotFound );
        }

        template <typename FixtureType>
        static void runListByGroupAndSurviveRestart( FixtureType& fixture )
        {
            SW_EXPECT_TRUE( write( fixture.getStore(), "save/b", makeText( "b" ) ) == LocalStoreResult::Ok );
            SW_EXPECT_TRUE( write( fixture.getStore(), "save/a", makeText( "a" ) ) == LocalStoreResult::Ok );
            SW_EXPECT_TRUE( write( fixture.getStore(), "save/c", makeText( "c" ) ) == LocalStoreResult::Ok );
            SW_EXPECT_TRUE( write( fixture.getStore(), "cfg/keys", makeText( "k" ) ) == LocalStoreResult::Ok );
            fixture.restart(); // 다시 켠 게임 — 같은 데이터
            LocalStoreCompletion listed;
            SW_REQUIRE_TRUE( waitCompletion( fixture.getStore(), fixture.getStore().submitList( "save/" ), listed ) );
            SW_REQUIRE_TRUE( listed._result == LocalStoreResult::Ok );
            SW_REQUIRE_EQUAL( size_t( 3 ), listed._listSlotInfo.size() );
            SW_EXPECT_TRUE( listed._listSlotInfo[0]._slot == "save/a" && listed._listSlotInfo[2]._slot == "save/c" );
            SW_EXPECT_TRUE( listed._listSlotInfo[0]._byteCount > 0 );
            SW_REQUIRE_TRUE( waitCompletion( fixture.getStore(), fixture.getStore().submitList( "" ), listed ) );
            SW_EXPECT_EQUAL( size_t( 4 ), listed._listSlotInfo.size() );
            SW_EXPECT_TRUE( read( fixture.getStore(), "cfg/keys" )._bytes == makeText( "k" ) );
        }

        template <typename FixtureType>
        static void runCompressionRoundTrips( FixtureType& fixture )
        {
            const CompressionCodecRegistrySubsystem* pRegistry = CompressionCodecRegistrySubsystem::getActive();
            const bool                               bZstd     = pRegistry != nullptr && pRegistry->isCodecRegistered( CompressionCodecKind::Zstd );
            LocalStoreWriteOptions                   options;
            options._compressionCodec = static_cast<uint8>( bZstd ? CompressionCodecKind::Zstd : CompressionCodecKind::RLE );
            vector<uint8> repetitiveBytes( 20000, 'x' );
            SW_EXPECT_TRUE( write( fixture.getStore(), "packed", repetitiveBytes, options ) == LocalStoreResult::Ok );
            vector<uint8> envelopeBytes;
            SW_REQUIRE_TRUE( fixture.getStorage().readSlot( "packed", envelopeBytes ) == LocalStoreResult::Ok );
            SW_EXPECT_TRUE( envelopeBytes.size() < repetitiveBytes.size() / 4 ); // 줄었다
            SW_EXPECT_TRUE( read( fixture.getStore(), "packed" )._bytes == repetitiveBytes );

            vector<uint8> noise( 4096 );
            uint32        state = 2463534242u;
            for ( uint8& value : noise )
            {
                state ^= state << 13;
                state ^= state >> 17;
                state ^= state << 5;
                value = static_cast<uint8>( state );
            }
            SW_EXPECT_TRUE( write( fixture.getStore(), "noise", noise, options ) == LocalStoreResult::Ok ); // 줄지 않으면 원문으로 둔다
            SW_EXPECT_TRUE( read( fixture.getStore(), "noise" )._bytes == noise );
        }

        template <typename FixtureType>
        static void runAuthenticatedRejectsATamperedByte( FixtureType& fixture )
        {
            LocalStoreWriteOptions options;
            options._seal = LocalStoreSeal::Authenticated;
            SW_EXPECT_TRUE( write( fixture.getStore(), "profile", makeText( "gold=100" ), options ) == LocalStoreResult::Ok );
            vector<uint8> envelopeBytes;
            SW_REQUIRE_TRUE( fixture.getStorage().readSlot( "profile", envelopeBytes ) == LocalStoreResult::Ok );
            const vector<uint8> body = makeText( "gold=100" );
            SW_EXPECT_TRUE( std::search( envelopeBytes.begin(), envelopeBytes.end(), body.begin(), body.end() ) != envelopeBytes.end() ); // 내용은 보인다
            SW_EXPECT_TRUE( read( fixture.getStore(), "profile", LocalStoreSeal::Authenticated )._bytes == body );
            envelopeBytes[LocalSealContext::kHeaderSize + 5] ^= 0x01; // "gold=1" → "gold=0"
            // 파일 바닥은 덮인 봉투를 직전 세대(`.prev`)로 남긴다. 봉인 슬롯은 그리로 돌아가지 않는다.
            SW_REQUIRE_TRUE( fixture.getStorage().writeSlot( "profile", envelopeBytes ) == LocalStoreResult::Ok );
            const LocalStoreCompletion tampered = read( fixture.getStore(), "profile", LocalStoreSeal::Authenticated );
            SW_EXPECT_TRUE( tampered._result == LocalStoreResult::Tampered );
            SW_EXPECT_TRUE( tampered._bytes.empty() );
        }

        template <typename FixtureType>
        static void runSealedSlotRejectsASpoofedOrWeakenedEnvelope( FixtureType& fixture )
        {
            LocalStoreWriteOptions sealedOptions;
            sealedOptions._seal = LocalStoreSeal::Encrypted;
            SW_REQUIRE_TRUE( write( fixture.getStore(), "account/link", makeText( "link-token:genuine" ), sealedOptions ) == LocalStoreResult::Ok );
            vector<uint8> originalBytes;
            SW_REQUIRE_TRUE( fixture.getStorage().readSlot( "account/link", originalBytes ) == LocalStoreResult::Ok );

            // 열쇠 없이 만든 None 봉투(CRC 만 맞춘다)를 바꿔 넣는다.
            const vector<uint8> spoofedBody = makeText( "link-token:forged" );
            vector<uint8>       spoofedBytes;
            SW_REQUIRE_TRUE( LocalSealContext::seal( LocalSealContext{}, spoofedBody.data(), spoofedBody.size(), LocalStoreWriteOptions{}, spoofedBytes ) == LocalStoreResult::Ok );
            SW_REQUIRE_TRUE( fixture.getStorage().writeSlot( "account/link", spoofedBytes ) == LocalStoreResult::Ok );
            const LocalStoreCompletion spoofed = read( fixture.getStore(), "account/link", LocalStoreSeal::Encrypted );
            SW_EXPECT_TRUE( spoofed._result == LocalStoreResult::Tampered );
            SW_EXPECT_TRUE( spoofed._bytes.empty() );

            // 진짜 봉투의 머리 봉인만 Authenticated 로 낮춘다. 바라는 봉인으로 읽어도, 낮춘 봉인으로 읽어도 열리지 않는다.
            vector<uint8> weakenedBytes = originalBytes;
            weakenedBytes[5]            = static_cast<uint8>( LocalStoreSeal::Authenticated );
            SW_REQUIRE_TRUE( fixture.getStorage().writeSlot( "account/link", weakenedBytes ) == LocalStoreResult::Ok );
            SW_EXPECT_TRUE( read( fixture.getStore(), "account/link", LocalStoreSeal::Encrypted )._result == LocalStoreResult::Tampered );
            SW_EXPECT_TRUE( read( fixture.getStore(), "account/link", LocalStoreSeal::Authenticated )._result == LocalStoreResult::Tampered );

            SW_REQUIRE_TRUE( fixture.getStorage().writeSlot( "account/link", originalBytes ) == LocalStoreResult::Ok );
            SW_EXPECT_TRUE( read( fixture.getStore(), "account/link", LocalStoreSeal::Encrypted )._bytes == makeText( "link-token:genuine" ) );
            SW_EXPECT_TRUE( read( fixture.getStore(), "account/link", LocalStoreSeal::None )._result == LocalStoreResult::Tampered ); // 봉인 슬롯을 None 으로 읽지 않는다
        }

        template <typename FixtureType>
        static void runEncryptedHidesTheBodyAndNeedsTheKey( FixtureType& fixture )
        {
            LocalStoreWriteOptions options;
            options._seal             = LocalStoreSeal::Encrypted;
            options._compressionCodec = static_cast<uint8>( CompressionCodecKind::RLE );
            const vector<uint8> body  = makeText( "link-token:abcdefabcdefabcdefabcdef" );
            SW_EXPECT_TRUE( write( fixture.getStore(), "account/link", body, options ) == LocalStoreResult::Ok );
            vector<uint8> envelopeBytes;
            SW_REQUIRE_TRUE( fixture.getStorage().readSlot( "account/link", envelopeBytes ) == LocalStoreResult::Ok );
            const vector<uint8> marker = makeText( "link-token" );
            SW_EXPECT_TRUE( std::search( envelopeBytes.begin(), envelopeBytes.end(), marker.begin(), marker.end() ) == envelopeBytes.end() ); // 평문이 없다
            SW_EXPECT_TRUE( read( fixture.getStore(), "account/link", LocalStoreSeal::Encrypted )._bytes == body );

            fixture.getKey()._fillByte = 0x11; // 다른 장치의 키
            SW_EXPECT_TRUE( read( fixture.getStore(), "account/link", LocalStoreSeal::Encrypted )._result == LocalStoreResult::WrongKey );
            fixture.getKey()._fillByte = 0x5A;
            envelopeBytes.back() ^= 0x80; // 태그. 직전 세대가 남아도 그리로 돌아가지 않는다(위와 같다)
            SW_REQUIRE_TRUE( fixture.getStorage().writeSlot( "account/link", envelopeBytes ) == LocalStoreResult::Ok );
            SW_EXPECT_TRUE( read( fixture.getStore(), "account/link", LocalStoreSeal::Encrypted )._result == LocalStoreResult::Tampered );
        }

        template <typename FixtureType>
        static void runNoneSealCatchesATamperedByteByCRC( FixtureType& fixture )
        {
            SW_EXPECT_TRUE( write( fixture.getStore(), "plain", makeText( "readable save" ) ) == LocalStoreResult::Ok );
            vector<uint8> envelopeBytes;
            SW_REQUIRE_TRUE( fixture.getStorage().readSlot( "plain", envelopeBytes ) == LocalStoreResult::Ok );
            envelopeBytes[LocalSealContext::kHeaderSize] ^= 0x20;
            SW_REQUIRE_TRUE( fixture.getStorage().eraseSlot( "plain" ) == LocalStoreResult::Ok ); // 직전 세대를 남기지 않는다(위와 같다)
            SW_REQUIRE_TRUE( fixture.getStorage().writeSlot( "plain", envelopeBytes ) == LocalStoreResult::Ok );
            SW_EXPECT_TRUE( read( fixture.getStore(), "plain" )._result == LocalStoreResult::Corrupt );
            envelopeBytes.resize( envelopeBytes.size() / 2 ); // 반쪽 파일
            SW_REQUIRE_TRUE( fixture.getStorage().writeSlot( "plain", envelopeBytes ) == LocalStoreResult::Ok );
            SW_EXPECT_TRUE( read( fixture.getStore(), "plain" )._result == LocalStoreResult::Corrupt );
        }

        template <typename FixtureType>
        static void runRejectsBadNamesAndOversizedSlots( FixtureType& fixture )
        {
            ILocalStore& store = fixture.getStore();
            SW_EXPECT_TRUE( write( store, "Save/Upper", makeText( "x" ) ) == LocalStoreResult::Invalid );
            SW_EXPECT_TRUE( write( store, "../escape", makeText( "x" ) ) == LocalStoreResult::Invalid );
            SW_EXPECT_TRUE( write( store, "a/b/c", makeText( "x" ) ) == LocalStoreResult::Invalid );
            SW_EXPECT_TRUE( write( store, "a/.hidden", makeText( "x" ) ) == LocalStoreResult::Invalid );
            SW_EXPECT_TRUE( write( store, "", makeText( "x" ) ) == LocalStoreResult::Invalid );
            SW_EXPECT_TRUE( write( store, "save/", makeText( "x" ) ) == LocalStoreResult::Invalid );
            LocalStoreCompletion listed;
            SW_REQUIRE_TRUE( waitCompletion( store, store.submitList( "save" ), listed ) ); // 접두는 `묶음/`
            SW_EXPECT_TRUE( listed._result == LocalStoreResult::Invalid );
            vector<uint8> oversizedBytes( static_cast<size_t>( ILocalStore::kMaxSlotSize ) + 1 );
            SW_EXPECT_TRUE( write( store, "huge", oversizedBytes ) == LocalStoreResult::Invalid );
            SW_EXPECT_TRUE( read( store, "huge" )._result == LocalStoreResult::NotFound );
        }

        template <typename FixtureType>
        static void runCompletionsComeInSubmitOrder( FixtureType& fixture )
        {
            ILocalStore&   store = fixture.getStore();
            vector<uint64> listRequestID;
            for ( int32 index = 0; index < 40; ++index )
            {
                const uint8 value = static_cast<uint8>( index );
                listRequestID.push_back( index % 2 == 0 ? store.submitWrite( "order", vector<uint8>{ value }, LocalStoreWriteOptions{} ) : store.submitRead( "order", LocalStoreSeal::None ) );
            }
            vector<LocalStoreCompletion> listCompletion;
            (void)waitUntil( [&]()
            {
                (void)store.pollCompletions( listCompletion );
                return listCompletion.size() >= listRequestID.size();
            } ); // 수는 아래에서 단언한다
            SW_REQUIRE_EQUAL( listRequestID.size(), listCompletion.size() );
            for ( size_t index = 0; index < listCompletion.size(); ++index )
            {
                SW_EXPECT_EQUAL( listRequestID[index], listCompletion[index]._requestID );
                if ( index % 2 == 1 )
                    SW_EXPECT_TRUE( listCompletion[index]._bytes == vector<uint8>{ static_cast<uint8>( index - 1 ) } ); // 바로 앞 쓰기를 본다
            }
            SW_EXPECT_EQUAL( 0, store.getPendingCount() );
        }

        template <typename FixtureType>
        static void runShutdownFinishesQueuedWrites( FixtureType& fixture )
        {
            ILocalStore& store = fixture.getStore();
            for ( int32 index = 0; index < 20; ++index )
            {
                (void)store.submitWrite( "flush", vector<uint8>{ static_cast<uint8>( index ) }, LocalStoreWriteOptions{} ); // 결과는 완료로 받는다
            }
            store.shutdown(); // 남은 쓰기를 끝까지
            vector<LocalStoreCompletion> listCompletion;
            (void)store.pollCompletions( listCompletion );
            SW_EXPECT_EQUAL( size_t( 20 ), listCompletion.size() );
            LocalStoreCompletion afterShutdown;
            SW_REQUIRE_TRUE( waitCompletion( store, store.submitRead( "flush", LocalStoreSeal::None ), afterShutdown ) );
            SW_EXPECT_TRUE( afterShutdown._result == LocalStoreResult::IOError );
            fixture.restart();
            SW_EXPECT_TRUE( read( fixture.getStore(), "flush" )._bytes == vector<uint8>{ 19 } );
        }
    };
} // namespace sw::test

/** @brief 계약 케이스 하나를 @p SuiteName 스위트에 만듭니다. */
#define SW_LOCAL_STORE_CONTRACT_CASE( SuiteName, FixtureType, CaseName, RunFunction ) \
    SW_TEST_CASE( SuiteName, CaseName )                                               \
    {                                                                                 \
        FixtureType fixture;                                                          \
        ::sw::test::LocalStoreContract::RunFunction( fixture );                       \
    }

/** @brief 계약 케이스 열을 @p SuiteName 스위트로 만듭니다. */
#define SW_LOCAL_STORE_CONTRACT_SUITE( SuiteName, FixtureType )                                                                                         \
    SW_LOCAL_STORE_CONTRACT_CASE( SuiteName, FixtureType, WriteReadOverwriteErase, runWriteReadOverwriteErase )                                         \
    SW_LOCAL_STORE_CONTRACT_CASE( SuiteName, FixtureType, ListByGroupAndSurviveRestart, runListByGroupAndSurviveRestart )                               \
    SW_LOCAL_STORE_CONTRACT_CASE( SuiteName, FixtureType, CompressionRoundTrips, runCompressionRoundTrips )                                             \
    SW_LOCAL_STORE_CONTRACT_CASE( SuiteName, FixtureType, AuthenticatedRejectsATamperedByte, runAuthenticatedRejectsATamperedByte )                     \
    SW_LOCAL_STORE_CONTRACT_CASE( SuiteName, FixtureType, EncryptedHidesTheBodyAndNeedsTheKey, runEncryptedHidesTheBodyAndNeedsTheKey )                 \
    SW_LOCAL_STORE_CONTRACT_CASE( SuiteName, FixtureType, SealedSlotRejectsASpoofedOrWeakenedEnvelope, runSealedSlotRejectsASpoofedOrWeakenedEnvelope ) \
    SW_LOCAL_STORE_CONTRACT_CASE( SuiteName, FixtureType, NoneSealCatchesATamperedByteByCRC, runNoneSealCatchesATamperedByteByCRC )                     \
    SW_LOCAL_STORE_CONTRACT_CASE( SuiteName, FixtureType, RejectsBadNamesAndOversizedSlots, runRejectsBadNamesAndOversizedSlots )                       \
    SW_LOCAL_STORE_CONTRACT_CASE( SuiteName, FixtureType, CompletionsComeInSubmitOrder, runCompletionsComeInSubmitOrder )                               \
    SW_LOCAL_STORE_CONTRACT_CASE( SuiteName, FixtureType, ShutdownFinishesQueuedWrites, runShutdownFinishesQueuedWrites )
