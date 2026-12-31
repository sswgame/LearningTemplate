#include "pch.h"

#include "Core/Delegate/Subscription.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/World/Character/Hit/MeleeSweepHistory.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"

#include <type_traits>

SW_TEST_FILE_BEGIN( TestMeleeSweepHistory )

using namespace sw;

namespace
{
    static_assert( std::is_default_constructible_v<MeleeHitParams> == false ); // 볼 층을 빠뜨린 스윕은 컴파일되지 않는다

    /** @brief 장부 하나와 프레임 넘기기입니다. 칼날은 X 축 위 (0,0,0) → (1,0,0) 입니다. */
    struct MeleeSweepHistoryTestFixture
    {
        static constexpr uint64 kAttackerID = 11;
        static constexpr uint32 kStep       = 5; ///< 휘두른 걸음(입력 틱)

        GameObjectManager _manager;
        MeleeSweepHistory _history;

        void advance( uint32 frameCount )
        {
            for ( uint32 frame = 0; frame < frameCount; ++frame )
            {
                _history.runMain( _manager, GameSeconds{ 1.0f / 60.0f } );
            }
        }

        void recordSweep()
        {
            MeleeHitParams params{ PhysicsLayerMask::makeAll() };
            params._radius = 0.2f;
            params._damage = 12.0f;
            params._step   = kStep;
            const vector<float3> listPrevious;
            vector<float3>       listCurrent;
            listCurrent.push_back( float3{ 0.0f, 0.0f, 0.0f } );
            listCurrent.push_back( float3{ 1.0f, 0.0f, 0.0f } );
            _history.record( kAttackerID, params, listPrevious, listCurrent );
        }
    };
} // namespace

/** @brief [MeleeSweepHistoryTest] 그 프레임 안팎의 스윕이 표적을 덮으면 인정하고 기록된 피해를 돌려준다. */
SW_TEST_CASE( MeleeSweepHistoryTest, ConfirmsAClaimTheBladeCovers )
{
    MeleeSweepHistoryTestFixture fixture;
    fixture.advance( 5 );
    fixture.recordSweep();
    MeleeHitParams params{ PhysicsLayerMask::makeAll() };
    MeleeHitClaim  claim{ MeleeSweepHistoryTestFixture::kStep + MeleeSweepHistory::kClaimSlackSteps, 3 };
    SW_EXPECT_TRUE( fixture._history.verify( MeleeSweepHistoryTestFixture::kAttackerID, claim, float3{ 0.5f, 0.6f, 0.0f }, 0.4f, &params ) == MeleeClaimResult::Confirmed );
    SW_EXPECT_NEAR( 12.0f, params._damage, 1e-5f );
}

/** @brief [MeleeSweepHistoryTest] 표적이 칼날 밖이면 스윕이 있어도 거절한다. */
SW_TEST_CASE( MeleeSweepHistoryTest, RefusesATargetOutsideTheBlade )
{
    MeleeSweepHistoryTestFixture fixture;
    fixture.recordSweep();
    const MeleeHitClaim claim{ MeleeSweepHistoryTestFixture::kStep, 3 };
    SW_EXPECT_TRUE( fixture._history.verify( MeleeSweepHistoryTestFixture::kAttackerID, claim, float3{ 0.5f, 3.0f, 0.0f }, 0.4f, nullptr ) == MeleeClaimResult::OutOfBlade );
}

/** @brief [MeleeSweepHistoryTest] 휘두른 적 없는 주장(다른 쪽의 스윕 · 먼 프레임)은 기록이 없어 거절한다 — 클라이언트가 맞음을 지어낼 수 없다. */
SW_TEST_CASE( MeleeSweepHistoryTest, RefusesAClaimWithoutASweep )
{
    MeleeSweepHistoryTestFixture fixture;
    fixture.recordSweep();
    const float3        center{ 0.5f, 0.1f, 0.0f };
    const MeleeHitClaim sameFrame{ MeleeSweepHistoryTestFixture::kStep, 3 };
    SW_EXPECT_TRUE( fixture._history.verify( 99, sameFrame, center, 0.4f, nullptr ) == MeleeClaimResult::NoSweep );
    const MeleeHitClaim farFrame{ MeleeSweepHistoryTestFixture::kStep + MeleeSweepHistory::kClaimSlackSteps + 1u, 3 };
    SW_EXPECT_TRUE( fixture._history.verify( MeleeSweepHistoryTestFixture::kAttackerID, farFrame, center, 0.4f, nullptr ) == MeleeClaimResult::NoSweep );
}

/** @brief [MeleeSweepHistoryTest] 보관 프레임이 지난 기록은 버린다. */
SW_TEST_CASE( MeleeSweepHistoryTest, DropsRecordsPastTheKeepWindow )
{
    MeleeSweepHistoryTestFixture fixture;
    fixture.recordSweep();
    const MeleeHitClaim claim{ MeleeSweepHistoryTestFixture::kStep, 3 };
    const float3        center{ 0.5f, 0.1f, 0.0f };
    fixture.advance( MeleeSweepHistory::kKeepFrameCount );
    SW_EXPECT_TRUE( fixture._history.verify( MeleeSweepHistoryTestFixture::kAttackerID, claim, center, 0.4f, nullptr ) == MeleeClaimResult::Confirmed );
    fixture.advance( 1 );
    SW_EXPECT_TRUE( fixture._history.verify( MeleeSweepHistoryTestFixture::kAttackerID, claim, center, 0.4f, nullptr ) == MeleeClaimResult::NoSweep );
}

/** @brief [MeleeSweepHistoryTest] 인정되면 표적을 창의 맞힘 목록에 더하고, 이미 있으면 더하지 않는다(창 하나에 한 번). 거절이면 목록은 그대로다. */
SW_TEST_CASE( MeleeSweepHistoryTest, ClaimHitAddsTheTargetOncePerWindow )
{
    MeleeSweepHistoryTestFixture fixture;
    GameObject*              pAttacker = fixture._manager.createGameObject( hashed_string( "Attacker" ) );
    GameObject*              pTarget   = fixture._manager.createGameObject( hashed_string( "Target" ) );
    MeleeHitParams           params{ PhysicsLayerMask::makeAll() };
    params._radius = 0.2f;
    params._damage = 5.0f;
    params._step   = MeleeSweepHistoryTestFixture::kStep;
    const vector<float3> listPrevious;
    vector<float3>       listCurrent;
    listCurrent.push_back( float3{ 0.0f, 0.0f, 0.0f } );
    listCurrent.push_back( float3{ 1.0f, 0.0f, 0.0f } );
    fixture._history.record( pAttacker->getObjectID(), params, listPrevious, listCurrent );

    vector<GameObjectHandle> listHitTarget;
    const MeleeHitClaim      claim{ MeleeSweepHistoryTestFixture::kStep, 3 };
    const float3             center{ 0.5f, 0.1f, 0.0f };
    SW_EXPECT_TRUE( fixture._history.claimHit( *pAttacker, *pTarget, claim, center, 0.4f, listHitTarget ) == MeleeClaimResult::Confirmed );
    SW_EXPECT_EQUAL( size_t{ 1 }, listHitTarget.size() );
    SW_EXPECT_TRUE( fixture._history.claimHit( *pAttacker, *pTarget, claim, center, 0.4f, listHitTarget ) == MeleeClaimResult::Confirmed );
    SW_EXPECT_EQUAL( size_t{ 1 }, listHitTarget.size() );

    vector<GameObjectHandle> listOther;
    SW_EXPECT_TRUE( fixture._history.claimHit( *pAttacker, *pTarget, claim, float3{ 0.5f, 9.0f, 0.0f }, 0.4f, listOther ) == MeleeClaimResult::OutOfBlade );
    SW_EXPECT_TRUE( listOther.empty() );
}

/**
 * @brief [MeleeSweepHistoryTest] 인정된 주장의 맞음은 스윕과 같은 `makeHitInfo` 로 만든다(덮은 토막의 방향 · 히트 존 · 기록의 이름과 피해)
 * @details 물리 씬이 없어 바디를 못 찾으므로 존은 비고 배율은 1 이다. 변이: `claimHit` 이 `HitInfo` 를 손으로 채우면 방향이 0 이라 진다.
 */
SW_TEST_CASE( MeleeSweepHistoryTest, ClaimHitBuildsTheHitLikeTheSweep )
{
    MeleeSweepHistoryTestFixture fixture;
    GameObject*              pAttacker = fixture._manager.createGameObject( hashed_string( "Attacker" ) );
    GameObject*              pTarget   = fixture._manager.createGameObject( hashed_string( "Target" ) );
    MeleeHitParams           params{ PhysicsLayerMask::makeAll() };
    params._type   = hashed_string( "Slash" );
    params._radius = 0.2f;
    params._damage = 7.0f;
    params._step   = MeleeSweepHistoryTestFixture::kStep;
    const vector<float3> listPrevious;
    vector<float3>       listCurrent;
    listCurrent.push_back( float3{ 0.0f, 0.0f, 0.0f } );
    listCurrent.push_back( float3{ 1.0f, 0.0f, 0.0f } );
    fixture._history.record( pAttacker->getObjectID(), params, listPrevious, listCurrent );

    HitInfo            received;
    uint32             hitCount = 0;
    const Subscription subscription = pTarget->getOrCreateEvents()._hitReceived.add( [&received, &hitCount]( const HitInfo& hit )
    {
        received = hit;
        ++hitCount;
    } );
    vector<GameObjectHandle> listHitTarget;
    const MeleeHitClaim      claim{ MeleeSweepHistoryTestFixture::kStep, 3 };
    SW_REQUIRE_TRUE( fixture._history.claimHit( *pAttacker, *pTarget, claim, float3{ 0.5f, 0.1f, 0.0f }, 0.4f, listHitTarget ) == MeleeClaimResult::Confirmed );
    SW_REQUIRE_EQUAL( 1u, hitCount );
    SW_EXPECT_TRUE( received._pInstigator == pAttacker );
    SW_EXPECT_TRUE( received._type == hashed_string( "Slash" ) );
    SW_EXPECT_NEAR( 7.0f, received._damage, 1e-5f );
    SW_EXPECT_NEAR( 1.0f, received._direction._x, 1e-5f );
    SW_EXPECT_NEAR( 1.0f, received._damageMultiplier, 1e-5f );
}

/** @brief [MeleeSweepHistoryTest] 주장의 전송 형식이 값을 그대로 옮기고, 모자란 바이트는 거절한다. */
SW_TEST_CASE( MeleeSweepHistoryTest, ClaimWireFormatRoundTrips )
{
    BitWriter           writer;
    const MeleeHitClaim sent{ 77, 123456789012ull };
    sent.write( writer );
    BitReader     reader( writer.getBytes().data(), writer.getByteCount() );
    MeleeHitClaim received;
    SW_REQUIRE_TRUE( MeleeHitClaim::read( reader, received ) );
    SW_EXPECT_EQUAL( 77u, received._step );
    SW_EXPECT_EQUAL( uint64{ 123456789012ull }, received._targetID );

    BitReader empty( writer.getBytes().data(), 0 );
    SW_EXPECT_FALSE( MeleeHitClaim::read( empty, received ) );
}

SW_TEST_FILE_END()
