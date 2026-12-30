#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Editor/Base/Commands/Scene/LightProbeBakeInput.h"

#include "Engine/Rendering/Graphics/Shader/Binding/GPULight.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Collision/PhysicsCastHit.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Binding/GPUTestLight.h"
#include "Unit/Engine/World/Physics/Scene/FakePhysicsScene.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestLightProbeBakeInput )
using namespace sw;

namespace
{
    /** @struct LightProbeBakeJobTestAccess @brief `LightProbeBakeJob` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LightProbeBakeJobTestAccess
    {
        static constexpr const utf8* kIsDone = "isDone";

        static bool isDone( const LightProbeBakeJob& self ) { return test::ReflectedMethod<bool()>::call( self, kIsDone ); }
    };

    /** @struct LightProbeBakeInputTestAccess @brief `LightProbeBakeInput` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LightProbeBakeInputTestAccess
    {
        static constexpr const utf8* kTryComputeLightIncidence = "tryComputeLightIncidence";

        static bool tryComputeLightIncidence( const GPULight& light, const float3& position, float3& outToLight, float32& outAttenuation, float32& outDistance ) { return test::ReflectedMethod<bool( const GPULight&, const float3&, float3&, float32&, float32& )>::callStatic<LightProbeBakeInput>( kTryComputeLightIncidence, light, position, outToLight, outAttenuation, outDistance ); }
    };

    using GPUTestLight = test::GPUTestLight;

    /** @brief 격자 전체를 한 번에 베이크합니다. 에디터는 프레임마다 나눠 굽는다(`LightProbeBakeJob`) — 결과는 같다. */
    expected<void> bakeGrid( const LightProbeGridLayout& layout, const LightProbeBakeInput& input, LightProbeGrid& outGrid )
    {
        outGrid.clear();
        LightProbeBakeJob job;
        expected<void>    begun = job.begin( layout, input );
        if ( begun.has_value() == false )
            return begun;
        (void)job.step( job.getProbeCount() );
        if ( job.takeGrid( outGrid ) == false )
            return sw::unexpected( Error{ Error::Type::InvalidArgument, "the light probe bake did not finish" } );
        return {};
    }

    /**
     * @brief 물리 씬 — 높이 0 의 무한한 바닥(위를 향한다) 하나입니다. 베이크가 쓰는 질의(레이캐스트)만 답하고 나머지는 닿지 않습니다.
     * @details 실제 물리 백엔드 없이 가림 · 튕김의 식을 본다. 바닥보다 아래에서 쏘거나 위로 쏜 레이는 닿지 않는다.
     */
    class FloorPhysicsScene final : public FakePhysicsScene3D
    {
    public:
        bool raycast( const float3& origin, const float3& direction, float32 maxDistance, const PhysicsQueryFilter& filter, CastHit& outHit ) const override
        {
            (void)filter;
            const bool bAway = origin._y <= 0.0f || direction._y >= 0.0f;
            if ( bAway )
                return false;
            const float32 distance = origin._y / -direction._y;
            if ( distance > maxDistance )
                return false;
            outHit           = CastHit{};
            outHit._point    = float3{ origin._x + direction._x * distance, 0.0f, origin._z + direction._z * distance };
            outHit._normal   = float3{ 0.0f, 1.0f, 0.0f };
            outHit._distance = distance;
            outHit._fraction = distance / maxDistance;
            return true;
        }
    };

    /** @brief 바닥 위 1 m 의 프로브 2 × 1 × 2, 빨간 방향광(위에서 아래로), 레이 512 개, 반사율 0.5 입니다. 하늘은 부르는 쪽이 정한다. */
    struct FloorBakeFixture
    {
        FloorPhysicsScene    _physics;
        LightProbeBakeInput  _input{};
        LightProbeGridLayout _layout{};

        FloorBakeFixture()
        {
            _input._pPhysics      = &_physics;
            GPULight light        = GPUTestLight::makeDirectional( float3{ 0.0f, -1.0f, 0.0f }, 2.0f );
            light._colorIntensity = float4{ 1.0f, 0.0f, 0.0f, 2.0f }; // 바닥 튕김은 빨강만 — 하늘(파랑)과 채널로 가른다
            _input._listLight.push_back( light );
            _input._sampleCount  = 512;
            _input._bounceAlbedo = 0.5f;
            _layout._origin      = float3{ 0.0f, 1.0f, 0.0f };
            _layout._spacing     = float3{ 1.0f, 1.0f, 1.0f };
            _layout._countX      = 2;
            _layout._countY      = 1;
            _layout._countZ      = 2;
        }
    };
} // namespace

/**
 * @brief [LightProbeBakerTest] 점광의 감쇠는 셰이더와 같은 모양이다 — 반경 밖 0, 중심 쪽으로 (1 − d / r)²
 */
SW_TEST_CASE( LightProbeBakerTest, PointLightIncidenceMatchesTheShader )
{
    const sw::GPULight light = GPUTestLight::makePoint( sw::float3{ 0.0f, 4.0f, 0.0f }, 8.0f, 2.0f );
    sw::float3         toLight{};
    float32            attenuation = 0.0f;
    float32            distance    = 0.0f;
    SW_REQUIRE_TRUE( LightProbeBakeInputTestAccess::tryComputeLightIncidence( light, sw::float3{ 0.0f, 0.0f, 0.0f }, toLight, attenuation, distance ) );
    SW_EXPECT_NEAR( 1.0f, toLight._y, 1e-5f );
    SW_EXPECT_NEAR( 4.0f, distance, 1e-5f );
    SW_EXPECT_NEAR( 0.25f, attenuation, 1e-5f ); // (1 − 4 / 8)²
    SW_REQUIRE_TRUE( LightProbeBakeInputTestAccess::tryComputeLightIncidence( light, sw::float3{ 0.0f, -5.0f, 0.0f }, toLight, attenuation, distance ) );
    SW_EXPECT_NEAR( 0.0f, attenuation, 1e-6f );
}

/**
 * @brief [LightProbeBakerTest] 면이 받는 직접광은 세기 × 감쇠 × max(0, n·l) 의 합이고, 등진 면은 0 이다
 */
SW_TEST_CASE( LightProbeBakerTest, DirectLightSumsFacingLights )
{
    sw::LightProbeBakeInput input{};
    input._listLight.push_back( GPUTestLight::makeDirectional( sw::float3{ 0.0f, -1.0f, 0.0f }, 1.5f ) );
    input._listLight.push_back( GPUTestLight::makePoint( sw::float3{ 0.0f, 2.0f, 0.0f }, 4.0f, 2.0f ) );
    const sw::float3 up = sw::LightProbeBakeInput::computeDirectLight( input, sw::float3{ 0.0f, 0.0f, 0.0f }, sw::float3{ 0.0f, 1.0f, 0.0f } );
    SW_EXPECT_NEAR( 1.5f + 2.0f * 0.25f, up._x, 1e-4f );
    const sw::float3 down = sw::LightProbeBakeInput::computeDirectLight( input, sw::float3{ 0.0f, 0.0f, 0.0f }, sw::float3{ 0.0f, -1.0f, 0.0f } );
    SW_EXPECT_NEAR( 0.0f, down._x, 1e-6f );
}

/**
 * @brief [LightProbeBakerTest] 물리 씬이 없으면 베이크하지 않는다 — 가림 없이 베이크한 프로브는 벽 너머의 빛을 담는다
 */
SW_TEST_CASE( LightProbeBakerTest, RefusesToBakeWithoutPhysics )
{
    sw::LightProbeBakeInput input{};
    input._sampleCount = 64;
    sw::LightProbeGridLayout layout{};
    layout._spacing = sw::float3{ 1.0f, 1.0f, 1.0f };
    layout._countX  = 2;
    layout._countY  = 2;
    layout._countZ  = 2;
    sw::LightProbeGrid grid{};
    SW_EXPECT_FALSE( bakeGrid( layout, input, grid ) );
    SW_EXPECT_TRUE( grid._listProbe.empty() );
}

/**
 * @brief [LightProbeBakerTest] 물리 씬이 있는 베이크 — 위쪽은 하늘(스카이 그러데이션), 아래쪽은 바닥이 튕긴 직접광이다. 스카이가 없으면 하늘 채널은 정확히 0 이다
 * @details 하늘은 파랑, 라이트는 빨강이라 두 항이 채널로 갈린다. 반구 계단을 SH9 로 투영하면 극에서 1.25 · 반대 극에서 −0.25 쯤이다(몬테카를로 잡음 포함).
 */
SW_TEST_CASE( LightProbeBakerTest, BakesSkyAboveAndFloorBounceBelow )
{
    FloorBakeFixture fixture;
    fixture._input._sky._zenithColor  = sw::float3{ 0.0f, 0.0f, 1.0f };
    fixture._input._sky._horizonColor = sw::float3{ 0.0f, 0.0f, 1.0f };
    fixture._input._sky._groundColor  = sw::float3{ 0.0f, 0.0f, 1.0f };
    fixture._input._sky._intensity    = 1.0f;
    sw::LightProbeGrid grid{};
    SW_REQUIRE_TRUE( bakeGrid( fixture._layout, fixture._input, grid ) );
    SW_REQUIRE_EQUAL( size_t( 4 ), grid._listProbe.size() );
    const sw::float3 up   = grid._listProbe[0].evaluateRadiance( sw::float3{ 0.0f, 1.0f, 0.0f } );
    const sw::float3 down = grid._listProbe[0].evaluateRadiance( sw::float3{ 0.0f, -1.0f, 0.0f } );
    SW_EXPECT_TRUE( up._z > 0.8f );   // 하늘
    SW_EXPECT_TRUE( down._z < 0.2f ); // 바닥이 가린다
    const sw::float3 floorLight = sw::LightProbeBakeInput::computeDirectLight( fixture._input, sw::float3{ 0.0f, 0.01f, 0.0f }, sw::float3{ 0.0f, 1.0f, 0.0f } );
    SW_EXPECT_NEAR( 2.0f, floorLight._x, 1e-4f );            // 바닥은 라이트를 정면으로 받는다(가려지지 않는다)
    SW_EXPECT_TRUE( down._x > 0.5f * floorLight._x * 0.8f ); // 반사율 0.5 의 튕김(극에서 1.25 배쯤)
    SW_EXPECT_TRUE( up._x < down._x );

    // 스카이가 없으면(세기 0) 하늘 채널의 계수는 모두 0 이다 — 대신 채울 기본 하늘이 없다.
    FloorBakeFixture noSky;
    sw::LightProbeGrid   darkGrid{};
    SW_REQUIRE_TRUE( bakeGrid( noSky._layout, noSky._input, darkGrid ) );
    for ( uint32 basis = 0; basis < sw::SH9Color::kBasisCount; ++basis )
    {
        SW_EXPECT_EQUAL( 0.0f, darkGrid._listProbe[0]._arrCoefficient[basis * sw::SH9Color::kChannelCount + 2] );
    }
}

/**
 * @brief [LightProbeBakerTest] 프로브 번호는 (z × Y + y) × X + x 순서다 — 베이크와 셰이더가 같은 번호로 찾는다
 */
SW_TEST_CASE( LightProbeBakerTest, ProbePositionFollowsTheIndexOrder )
{
    sw::LightProbeGridLayout layout{};
    layout._origin  = sw::float3{ -2.0f, 0.5f, 3.0f };
    layout._spacing = sw::float3{ 2.0f, 1.5f, 4.0f };
    layout._countX  = 2;
    layout._countY  = 3;
    layout._countZ  = 2;
    const sw::float3 position = sw::LightProbeBakeJob::computeProbePosition( layout, 11u ); // 칸 (1, 2, 1)
    SW_EXPECT_NEAR( 0.0f, position._x, 1e-5f );
    SW_EXPECT_NEAR( 3.5f, position._y, 1e-5f );
    SW_EXPECT_NEAR( 7.0f, position._z, 1e-5f );
}

/**
 * @brief [LightProbeBakerTest] 나눠 베이크(프레임마다 프로브 하나)는 한 번에 베이크한 것과 비트까지 같다 — 에디터의 나눠 베이크가 결과를 바꾸지 않는다
 */
SW_TEST_CASE( LightProbeBakerTest, SteppedBakeMatchesOneShotBake )
{
    FloorBakeFixture fixture;
    sw::LightProbeGrid   oneShot{};
    SW_REQUIRE_TRUE( bakeGrid( fixture._layout, fixture._input, oneShot ) );

    sw::LightProbeBakeJob job;
    SW_REQUIRE_TRUE( job.begin( fixture._layout, fixture._input ) );
    SW_EXPECT_EQUAL( 4u, job.getProbeCount() );
    uint32 stepCount = 0;
    while ( job.step( 1 ) == false )
    {
        ++stepCount;
        SW_REQUIRE_TRUE( stepCount < 16u );
    }
    SW_EXPECT_EQUAL( 3u, stepCount );
    SW_EXPECT_TRUE( LightProbeBakeJobTestAccess::isDone( job ) );
    sw::LightProbeGrid stepped{};
    SW_REQUIRE_TRUE( job.takeGrid( stepped ) );
    SW_REQUIRE_EQUAL( oneShot._listProbe.size(), stepped._listProbe.size() );
    for ( size_t probeIndex = 0; probeIndex < oneShot._listProbe.size(); ++probeIndex )
    {
        for ( uint32 index = 0; index < sw::SH9Color::kCoefficientCount; ++index )
        {
            SW_EXPECT_EQUAL( oneShot._listProbe[probeIndex]._arrCoefficient[index], stepped._listProbe[probeIndex]._arrCoefficient[index] );
        }
    }
    sw::LightProbeGrid again{};
    SW_EXPECT_FALSE( job.takeGrid( again ) ); // 넘긴 뒤 작업은 비어 있다
}

/**
 * @brief [LightProbeBakerTest] 몇 걸음 뒤 "남은 것 모두" 걸음(`UINT32_MAX`)도 베이크를 끝낸다 — 다음 번호 + 걸음 수가 넘쳐 끝이 작아지면 베이크가 멈춘 채 남았다
 */
SW_TEST_CASE( LightProbeBakerTest, AnUnboundedStepFinishesAfterPartialSteps )
{
    FloorBakeFixture     fixture;
    sw::LightProbeBakeJob job;
    SW_REQUIRE_TRUE( job.begin( fixture._layout, fixture._input ) );
    SW_REQUIRE_TRUE( job.getProbeCount() > 1u );
    SW_EXPECT_FALSE( job.step( 1 ) );
    SW_EXPECT_TRUE( job.step( std::numeric_limits<uint32>::max() ) );
    SW_EXPECT_TRUE( LightProbeBakeJobTestAccess::isDone( job ) );
}

/**
 * @brief [LightProbeBakerTest] 편집 중(시작 전) 씬의 정적 콜라이더로 세운 가림 씬으로 베이크한다 — 열린 자리의 프로브는 하늘과 바닥 튕김을, 방 안의 프로브는 아무 빛도 받지 않는다
 * @details 방은 바닥 위 x 4..6 · y 0..2 · z −1..1 을 지붕과 벽 넷으로 닫는다. 빛은 위에서 오고 지붕이 가리므로 방 안의 면은 직접광이 0 이고,
 *          하늘 방향은 모두 벽에 닿는다 — 방 안 프로브의 계수는 정확히 0 이어야 한다(가림이 새면 하늘 · 튕김이 섞인다).
 *          시작하지 않았으므로 플레이 물리 씬은 없다(에디터의 편집 모드). 열린 프로브 위의 동적 상자는 베이크에 들지 않아야 한다 — 들면 위쪽 하늘이 가려진다.
 */
SW_TEST_CASE( LightProbeBakerTest, StaticCollidersOccludeTheEnclosedProbeBeforePlay )
{
    sw::GameObjectManager manager;
    const auto            spawnBox = [&manager]( const utf8* pName, const sw::float3& center, const sw::float3& halfExtents, sw::PhysicsBodyType bodyType )
    {
        sw::GameObject*         pObject = manager.createGameObject( sw::hashed_string( pName ) );
        sw::RigidBodyComponent* pBody   = pObject->addComponent<sw::RigidBodyComponent>();
        sw::PhysicsShapeDesc3D  box;
        box._halfExtents = halfExtents;
        pBody->setShape( box );
        pBody->setBodyType( bodyType );
        pBody->setLocalPosition( center );
    };
    constexpr sw::PhysicsBodyType kStatic = sw::PhysicsBodyType::Static;
    spawnBox( "Floor", sw::float3{ 0.0f, -0.5f, 0.0f }, sw::float3{ 20.0f, 0.5f, 20.0f }, kStatic );
    spawnBox( "Roof", sw::float3{ 5.0f, 2.1f, 0.0f }, sw::float3{ 1.2f, 0.1f, 1.2f }, kStatic );
    spawnBox( "WallWest", sw::float3{ 3.9f, 1.0f, 0.0f }, sw::float3{ 0.1f, 1.2f, 1.2f }, kStatic );
    spawnBox( "WallEast", sw::float3{ 6.1f, 1.0f, 0.0f }, sw::float3{ 0.1f, 1.2f, 1.2f }, kStatic );
    spawnBox( "WallSouth", sw::float3{ 5.0f, 1.0f, -1.1f }, sw::float3{ 1.2f, 1.2f, 0.1f }, kStatic );
    spawnBox( "WallNorth", sw::float3{ 5.0f, 1.0f, 1.1f }, sw::float3{ 1.2f, 1.2f, 0.1f }, kStatic );
    spawnBox( "Crate", sw::float3{ -5.0f, 3.0f, 0.0f }, sw::float3{ 1.0f, 0.1f, 1.0f }, sw::PhysicsBodyType::Dynamic );
    manager.flushSceneTransforms();
    sw::ScenePhysicsSubsystem& scenePhysics = manager.getSubsystem<sw::ScenePhysicsSubsystem>();
    SW_EXPECT_NULL( scenePhysics.findScene3D() ); // 편집 중에는 플레이 물리 씬이 없다
    const sw::unique_ptr<sw::IPhysicsScene3D> pOccluders = scenePhysics.createStaticScene3D();
    SW_REQUIRE_NOT_NULL( pOccluders.get() );
    SW_EXPECT_EQUAL( 6u, pOccluders->getBodyCount() ); // 정적 여섯만 — 동적 상자는 빠진다

    sw::LightProbeBakeInput input{};
    input._pPhysics       = pOccluders.get();
    input._sampleCount    = 512;
    input._bounceAlbedo   = 0.5f;
    sw::GPULight light    = GPUTestLight::makeDirectional( sw::float3{ 0.0f, -1.0f, 0.0f }, 2.0f );
    light._colorIntensity = sw::float4{ 1.0f, 0.0f, 0.0f, 2.0f };
    input._listLight.push_back( light );
    input._sky._zenithColor  = sw::float3{ 0.0f, 0.0f, 1.0f };
    input._sky._horizonColor = sw::float3{ 0.0f, 0.0f, 1.0f };
    input._sky._groundColor  = sw::float3{ 0.0f, 0.0f, 1.0f };
    input._sky._intensity    = 1.0f;
    sw::LightProbeGridLayout layout{};
    layout._origin  = sw::float3{ -5.0f, 1.0f, 0.0f }; // 프로브 0 은 열린 자리, 프로브 1 은 방 안(5, 1, 0)
    layout._spacing = sw::float3{ 10.0f, 1.0f, 1.0f };
    layout._countX  = 2;
    layout._countY  = 1;
    layout._countZ  = 1;
    sw::LightProbeGrid grid{};
    SW_REQUIRE_TRUE( bakeGrid( layout, input, grid ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), grid._listProbe.size() );

    const sw::float3 openUp   = grid._listProbe[0].evaluateRadiance( sw::float3{ 0.0f, 1.0f, 0.0f } );
    const sw::float3 openDown = grid._listProbe[0].evaluateRadiance( sw::float3{ 0.0f, -1.0f, 0.0f } );
    SW_EXPECT_TRUE( openUp._z > 0.8f );   // 하늘
    SW_EXPECT_TRUE( openDown._x > 0.5f ); // 빛을 받은 바닥의 튕김(반사율 0.5 × 2)
    for ( uint32 index = 0; index < sw::SH9Color::kCoefficientCount; ++index )
    {
        SW_EXPECT_EQUAL( 0.0f, grid._listProbe[1]._arrCoefficient[index] ); // 방 안 — 하늘도 직접광도 닿지 않는다
    }
}

SW_TEST_FILE_END()
