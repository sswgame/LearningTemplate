// ClothWindTest — 씬의 바람(`WindComponent`)이 천을 민다: 바람 없는 씬은 곧게 걸리고, 바람이 있으면 바람 쪽으로 날리며, `_windDrag` 0 인 천은 바람을 받지 않는다. 디바이스 없음(nogpu).
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Physics/Cloth/ClothComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Field/WindComponent.h"

#include "Framework/TestCaseRegistration.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestClothWind )

using namespace sw;

namespace
{
    struct ClothWindTestUtil
    {
        static constexpr float32     kFrame         = 1.0f / 60.0f;
        static constexpr const utf8* kSoftBodyField = "_softBody"; ///< `PROPERTY( Transient )` 개발 구성 칸

        /** @brief 아랫줄 가운데가 걸린 자리(원점)에서 +Z 로 벗어난 거리(m)입니다. */
        static float32 computeBottomZ( const ClothComponent& cloth )
        {
            const vector<float3>& listVertex = cloth.getVertices();
            const size_t          columns    = cloth.getColumnCount();
            if ( listVertex.size() < columns )
                return 0.0f;
            float32 sum = 0.0f;
            for ( size_t column = 0; column < columns; ++column )
            {
                sum += listVertex[listVertex.size() - columns + column]._z;
            }
            return sum / static_cast<float32>( columns );
        }

        /** @brief 돌린 결과입니다. */
        struct ClothRun
        {
            float32 _bottomZ{ 0.0f }; ///< 마지막 프레임의 아랫줄 +Z 거리(m)
            uint32  _frameCount{ 0 }; ///< 돈 프레임 수
        };

        /**
         * @brief 원점에 건 천 하나를 +Z 풍속 @p windSpeed(0 이면 바람 컴포넌트 없음)에서 돌립니다. 아랫줄의 +Z 거리가 @p stopZ 를 넘거나 @p maxFrameCount 프레임이 되면 멈춥니다.
         */
        static ClothRun simulateCloth( float32 windSpeed, float32 windDrag, uint32 maxFrameCount, float32 stopZ )
        {
            GameObjectManager manager;
            GameObject*       pObject     = manager.createGameObject( hashed_string( "Curtain" ) );
            GameObject*       pWindObject = manager.createGameObject( hashed_string( "Wind" ) );
            ClothComponent*   pCloth      = pObject != nullptr ? pObject->addComponent<ClothComponent>() : nullptr;
            WindComponent*    pWind       = pWindObject != nullptr && windSpeed > 0.0f ? pWindObject->addComponent<WindComponent>() : nullptr;
            SW_EXPECT_TRUE( pCloth != nullptr );
            if ( pCloth == nullptr )
                return ClothRun{ MathUtil::kMaxFloat, 0 };
            pCloth->setLayer( hashed_string( "Default" ) ); // 프로필은 필수 칸이다 — 비면 천을 만들지 않는다
            pCloth->setWindDrag( windDrag );
            if ( pWind != nullptr )
            {
                pWind->setDirection( MathUtil::kHalfPi );
                pWind->setSpeed( windSpeed );
            }
            manager.beginPlay();
            ClothRun run{};
            while ( run._frameCount < maxFrameCount && run._bottomZ <= stopZ )
            {
                manager.update( GameSeconds{ kFrame } );
                ++run._frameCount;
                run._bottomZ = computeBottomZ( *pCloth );
            }
            SW_EXPECT_TRUE( test::ReflectedFieldRead::readReference<PhysicsSoftBodyHandle>( *pCloth, kSoftBodyField ).isValid() ); // 천이 만들어졌다
            return run;
        }
    };
} // namespace

/**
 * @brief [ClothWindTest] 바람은 천을 바람 쪽으로 날리고, 같은 프레임 수 동안 바람 없는 씬은 곧게 걸리며 항력 0 은 바람을 받지 않는다
 * @details 바람 쪽이 0.1 m 를 넘는 프레임에서 멈추고(상한 2 초) 비교 둘을 그 프레임 수만큼 돌린다. 프레임마다 물리 스텝이 워커와 합류해
 *          병렬 ctest 가 코어를 나눠 쓰는 묶음 검증의 ASan 에서는 2 초 고정 셋이 30 초 시한을 넘겼다.
 */
SW_TEST_CASE( ClothWindTest, WindBlowsTheClothDownwind )
{
    constexpr uint32                  kMaxFrameCount = 120;
    const ClothWindTestUtil::ClothRun windRun        = ClothWindTestUtil::simulateCloth( 8.0f, 1.0f, kMaxFrameCount, 0.1f );
    SW_EXPECT_TRUE( windRun._bottomZ > 0.1f );
    SW_EXPECT_NEAR( 0.0f, ClothWindTestUtil::simulateCloth( 0.0f, 1.0f, windRun._frameCount, MathUtil::kMaxFloat )._bottomZ, 0.01f );
    SW_EXPECT_NEAR( 0.0f, ClothWindTestUtil::simulateCloth( 8.0f, 0.0f, windRun._frameCount, MathUtil::kMaxFloat )._bottomZ, 0.01f );
}

/**
 * @brief [ClothWindTest] 돌풍의 위상은 씬에 하나다 — 늦게 생긴 천도 먼저 있던 천과 같은 바람을 받는다
 * @details 두 천은 같은 자리 · 같은 모양이고 늦은 천은 돌풍이 반 주기 지난 뒤에 생긴다. 앞 천은 고정 방식을 다시 넣어 같은 프레임에 다시 걸어 출발 모양을 맞춘다.
 *          변이: 천마다 시각을 세면 앞 천은 돌풍의 골, 늦은 천은 처음 위상에서 시작해 벌어진다.
 */
SW_TEST_CASE( ClothWindTest, LateClothSharesTheGustPhase )
{
    using Util = ClothWindTestUtil;
    GameObjectManager manager;
    WindComponent*    pWind  = manager.createGameObject( hashed_string( "Wind" ) )->addComponent<WindComponent>();
    ClothComponent*   pEarly = manager.createGameObject( hashed_string( "Early" ) )->addComponent<ClothComponent>();
    SW_REQUIRE_NOT_NULL( pWind );
    SW_REQUIRE_NOT_NULL( pEarly );
    pEarly->setLayer( hashed_string( "Default" ) );
    pWind->setDirection( MathUtil::kHalfPi );
    pWind->setSpeed( 6.0f );
    test::ReflectedFieldRead::edit<WindSettings>( *pWind, "_settings" )._gustStrength  = 2.0f;
    test::ReflectedFieldRead::edit<WindSettings>( *pWind, "_settings" )._gustFrequency = 1.0f;
    manager.beginPlay();
    for ( uint32 frame = 0; frame < 30; ++frame )
    {
        manager.update( GameSeconds{ Util::kFrame } );
    }

    ClothComponent* pLate = manager.createGameObject( hashed_string( "Late" ) )->addComponent<ClothComponent>();
    SW_REQUIRE_NOT_NULL( pLate );
    pLate->setLayer( hashed_string( "Default" ) );
    manager.update( GameSeconds{ Util::kFrame } ); // 늦은 천의 시작(beginPlay)까지 흘린다
    pLate->setPinMode( ClothPinMode::TopEdge );
    pEarly->setPinMode( ClothPinMode::TopEdge );
    for ( uint32 frame = 0; frame < 20; ++frame )
    {
        manager.update( GameSeconds{ Util::kFrame } );
    }
    SW_EXPECT_TRUE( Util::computeBottomZ( *pEarly ) > 0.01f );
    SW_EXPECT_NEAR( Util::computeBottomZ( *pEarly ), Util::computeBottomZ( *pLate ), 1.0e-3f );
}

/** @brief [ClothWindTest] 풍속은 돌풍만큼 커지고 방향은 그대로다 — 돌풍 0 이면 풍속 그대로 */
SW_TEST_CASE( ClothWindTest, GustRaisesTheWindSpeed )
{
    WindSettings wind;
    wind._direction     = float2{ 0.0f, 1.0f };
    wind._speed         = 10.0f;
    wind._gustStrength  = 0.0f;
    wind._gustFrequency = 0.25f;
    const float3 steady = wind.computeVelocity( float3{}, 3.0f );
    SW_EXPECT_NEAR( 10.0f, steady._z, 1.0e-3f );
    SW_EXPECT_NEAR( 0.0f, steady._x, 1.0e-6f );
    wind._gustStrength = 0.5f;
    // 시각 1 초 · 0.25 Hz 는 사인의 꼭대기(1)라 돌풍이 다 찬다.
    SW_EXPECT_NEAR( 15.0f, wind.computeVelocity( float3{}, 1.0f )._z, 1.0e-3f );
}

SW_TEST_FILE_END()
