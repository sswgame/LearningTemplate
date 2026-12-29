/**
 * @file FakeLoginCrypto.h
 * @brief 계정 키트 테스트가 함께 쓰는 결정적인 가짜 암호 · 비밀번호 해시와 로그인 설정입니다(Tests 폴더라 배포에 없다). 같은 입력이면 같은 해시, 난수는 세는 값이다.
 */
#pragma once
#include "Core/Base/atomic.h"
#include "Core/Hash/Hash.h"
#include "Core/Task/TaskSubsystem.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginLogicDesc.h"

#include "Framework/TestWait.h"

namespace sw::test
{
    /** @brief 키를 쓰는 해시는 키와 정보를 출력 바이트마다 다시 섞어, 키나 본문이 한 바이트라도 다르면 값이 다르다. 규칙(저장 · 비교 · 티켓 확인)만 본다. */
    class FakeLoginCrypto final : public ILoginCrypto
    {
    public:
        bool fillRandom( uint8* pOut, int32 size ) override
        {
            for ( int32 index = 0; index < size; ++index )
            {
                pOut[index] = static_cast<uint8>( ++_counter );
            }
            return true;
        }
        bool tryComputeKeyedHash( const uint8* pKey, int32 keySize, const uint8* pInfo, int32 infoSize, uint8* pOut, int32 outSize ) override
        {
            return fill( pKey, keySize, pInfo, infoSize, pOut, outSize );
        }

        /** @brief @p pA · @p pB 를 섞은 @p outSize 바이트입니다. 가짜 비밀번호 해시도 이것으로 만든다. */
        static bool fill( const uint8* pA, int32 aSize, const uint8* pB, int32 bSize, uint8* pOut, int32 outSize )
        {
            Hasher hasher;
            for ( int32 index = 0; index < outSize; ++index )
            {
                for ( int32 a = 0; a < aSize; ++a )
                {
                    hasher.add( pA[a] );
                }
                for ( int32 b = 0; b < bSize; ++b )
                {
                    hasher.add( pB[b] );
                }
                hasher.add( static_cast<uint8>( index ) );
                pOut[index] = static_cast<uint8>( hasher.finish() >> 24 );
            }
            return true;
        }

    private:
        uint32 _counter{ 0 };
    };

    /**
     * @brief 결정적인 가짜 비밀번호 해시입니다. 부른 수와 "작업 풀 워커가 아닌 스레드에서 불렸다" 를 셉니다(스레드 안전 — 워커가 부른다).
     * @details 메모리 저장소는 맡긴 스레드(테스트 스레드)에서 일을 돌리므로, 해시가 저장소 일 안에서 돌면 워커가 아닌 스레드에서 불린다(감사 O-3 이전 모양).
     *          `_bHeld` 가 참인 동안 해시는 끝나지 않는다(상한 `kHashWait`). 로그인이 커밋 앞 어느 단계에 있는지를 워커 속도와 상관없이 정할 때 쓴다.
     */
    class FakeWorkerHasher final : public IPasswordHasher
    {
    public:
        static constexpr Duration kHashWait = Duration::fromSeconds( 10 ); ///< 해시 하나를 붙잡아 두는 상한(실패해도 멈추지 않게)

        atomic<int32> _callCount{ 0 };
        atomic<int32> _offWorkerCount{ 0 };
        atomic<bool>  _bHeld{ false };

        bool tryComputePasswordHash( string_view password, const uint8* pSalt, int32 saltSize, const NetPasswordHashParams& params, uint8* pOut, int32 outSize ) override
        {
            (void)params;
            (void)TestRunner::waitUntil( [this]() { return _bHeld.load( std::memory_order_acquire ) == false; }, kHashWait );
            if ( TaskSubsystem::isOnPoolWorkerThread() == false )
                _offWorkerCount.fetch_add( 1, std::memory_order_relaxed );
            _callCount.fetch_add( 1, std::memory_order_relaxed );
            Hasher hasher;
            for ( const utf8 character : password )
            {
                hasher.add( static_cast<uint8>( character ) );
            }
            for ( int32 index = 0; index < saltSize; ++index )
            {
                hasher.add( pSalt[index] );
            }
            for ( int32 index = 0; index < outSize; ++index )
            {
                hasher.add( static_cast<uint8>( index ) );
                pOut[index] = static_cast<uint8>( hasher.finish() >> 24 );
            }
            return true;
        }
    };

    struct LoginTestUtil
    {
        /** @brief 세 로그인 테스트가 함께 쓰는 수명 · 잠금 칸입니다. 해시 줄 · 창 상한처럼 테스트마다 다른 칸은 부르는 쪽이 더한다. */
        static LoginLogicDesc makeBaseSettings()
        {
            LoginLogicDesc settings;
            settings._sessionLifetime     = Duration::fromMilliseconds( 43200000 );
            settings._reconnectGrace      = Duration::fromMilliseconds( 120000 );
            settings._tombstoneLifetime   = Duration::fromMilliseconds( 600000 );
            settings._ticketLifetime      = Duration::fromMilliseconds( 60000 );
            settings._lockout             = Duration::fromMilliseconds( 300000 );
            settings._attemptRefill       = Duration::fromMilliseconds( 2000 );
            settings._deletionGrace       = Duration::fromMilliseconds( 2592000000ll );
            settings._revocationScan      = Duration::fromMilliseconds( 60000 );
            settings._revocationBatchSize = 16;
            settings._maxFailedCount      = 5;
            return settings;
        }

        /**
         * @brief 작업 풀의 일(해시 워커)이 모두 끝나거나 @p timeout 이 지날 때까지 잡니다. 끝난 해시는 다음 `update` 가 잇는다.
         * @details 작업 풀 일을 돕지 않는다 — 돕는 기다림(`waitAll`)은 해시를 이 스레드에서 돌려 `FakeWorkerHasher::_offWorkerCount` 를 올린다.
         */
        [[nodiscard]] static bool waitForPasswordHashes( TaskSubsystem& taskManager, Duration timeout )
        {
            return TestRunner::waitUntil( [&taskManager]()
            { return taskManager.getActiveTaskCount() == 0; }, timeout );
        }
    };
} // namespace sw::test
