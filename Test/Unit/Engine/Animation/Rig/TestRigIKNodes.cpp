#include "pch.h"

#include "Core/Base/Duration.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Rig/RigAsset.h"
#include "Engine/Animation/Rig/RigIKSolver.h"
#include "Engine/Animation/Rig/RigInstance.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Animation/Skeletal/Skeleton.h"

#include "Framework/TestCaseRegistration.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestRigIKNodes )

using namespace sw;

namespace
{
    /** @brief 리그 인스턴스의 평가 횟수를 칸으로 읽습니다(`PROPERTY( Transient )` 개발 구성 칸). */
    struct RigInstanceTestAccess
    {
        static constexpr const utf8* kEvaluationCountField = "_evaluationCount";

        static uint64 getEvaluationCount( const RigInstance& instance ) { return test::ReflectedFieldRead::readReference<DevCounter>( instance, kEvaluationCountField ).get(); }
    };

    /** @brief 시험 몸의 본 번호입니다. 목표 본(`goal` · `pole` · `anchor`)은 루트 아래에 있어 몸을 움직여도 따라가지 않습니다. */
    enum RigIKTestBone : uint32
    {
        kRoot = 0,
        kPelvis,
        kHipL,
        kKneeL,
        kFootL,
        kHipR,
        kKneeR,
        kFootR,
        kArm,
        kFore,
        kHand,
        kTip,
        kGoal,
        kPole,
        kAnchor,
    };

    /** @brief 왼쪽은 @p _leftY, 오른쪽은 @p _rightY 높이의 평지입니다. 쏜 광선을 기억합니다. */
    class FakeRigGround final : public IRigGroundQuery
    {
    public:
        float3  _lastOrigin{};
        float3  _lastDirection{};
        float3  _normal{ 0.0f, 1.0f, 0.0f };
        float32 _lastMaxDistance{ 0.0f };
        float32 _leftY{ 0.0f };
        float32 _rightY{ 0.0f };
        uint8   _bHasGround{ SW_TRUE };

        bool raycastGround( const float3& origin, const float3& direction, float32 maxDistance, RigGroundHit& outHit ) const override
        {
            FakeRigGround& self   = const_cast<FakeRigGround&>( *this ); // 시험 기록만 고친다
            self._lastOrigin      = origin;
            self._lastDirection   = direction;
            self._lastMaxDistance = maxDistance;
            if ( _bHasGround == SW_FALSE )
                return false;
            outHit._position = float3{ origin._x, origin._x < 0.0f ? _leftY : _rightY, origin._z };
            outHit._normal   = _normal;
            return true;
        }
    };

    /** @brief z = @p _wallZ 에 선 벽입니다(법선 -Z). +Z 로 쏜 광선만 닿습니다. */
    class FakeRigWallQuery final : public IRigGroundQuery
    {
    public:
        float32 _wallZ{ 0.5f };
        uint8   _bHasWall{ SW_TRUE };

        bool raycastGround( const float3& origin, const float3& direction, float32 maxDistance, RigGroundHit& outHit ) const override
        {
            if ( _bHasWall == SW_FALSE || direction._z < 1.0e-4f )
                return false;
            const float32 distance = ( _wallZ - origin._z ) / direction._z;
            if ( distance < 0.0f || distance > maxDistance )
                return false;
            outHit._position = origin + direction * distance;
            outHit._normal   = float3{ 0.0f, 0.0f, -1.0f };
            return true;
        }
    };

    /** @brief 두 다리와 네 마디 팔을 가진 몸에 리그 노드 한 줄을 묶어 돌립니다. 대상은 `Goal` · `Pole` · `Anchor` 입니다. */
    struct RigIKTest
    {
        Skeleton         _skeleton;
        RigInstance      _instance;
        Pose             _pose;
        vector<float4x4> _models;

        RigIKTest()
            : _skeleton{}
            , _instance{}
            , _pose{}
            , _models{}
        {
            const auto add = [this]( const utf8* pName, int32 parent, const float3& offset )
            {
                BoneTransform transform{};
                transform._translation = offset;
                (void)_skeleton.addBone( hashed_string( pName ), parent, transform );
            };
            add( "root", -1, float3{} );
            add( "pelvis", kRoot, float3{ 0.0f, 1.0f, 0.0f } );
            add( "hip.l", kPelvis, float3{ -0.2f, 0.0f, 0.0f } );
            add( "knee.l", kHipL, float3{ 0.0f, -0.45f, 0.02f } ); // 곧게 펴지 않아 무릎 방향이 정해진다
            add( "foot.l", kKneeL, float3{ 0.0f, -0.45f, -0.02f } );
            add( "hip.r", kPelvis, float3{ 0.2f, 0.0f, 0.0f } );
            add( "knee.r", kHipR, float3{ 0.0f, -0.45f, 0.02f } );
            add( "foot.r", kKneeR, float3{ 0.0f, -0.45f, -0.02f } );
            add( "arm", kPelvis, float3{ 0.0f, 0.5f, 0.0f } );
            add( "fore", kArm, float3{ 0.0f, 0.3f, 0.0f } );
            add( "hand", kFore, float3{ 0.0f, 0.3f, 0.0f } );
            add( "tip", kHand, float3{ 0.0f, 0.2f, 0.0f } );
            add( "goal", kRoot, float3{} );
            add( "pole", kRoot, float3{} );
            add( "anchor", kRoot, float3{} );
            _pose.setToReference( _skeleton );
            refreshModel();
        }

        /** @brief 노드 한 줄을 읽어 묶습니다. 읽기나 묶기가 실패하면 false 입니다. */
        [[nodiscard]] bool load( string_view nodeLine, string_view extraTargets = {} )
        {
            StringBuilder<constant::buffer::kMax1024> xml;
            xml.appendFormat( R"(<RigAsset><targets><item name="Goal" bone="goal" /><item name="Pole" bone="pole" /><item name="Anchor" bone="anchor" />%#</targets><nodes>%#</nodes></RigAsset>)", extraTargets,
                              nodeLine );
            shared_ptr<RigAsset> asset = make_shared<RigAsset>();
            if ( asset->loadFromDetachedText( xml.view(), "test.rig.xml" ) == false )
                return false;
            return _instance.initialize( asset, _skeleton, nullptr, "test" );
        }

        void setBone( uint32 bone, const float3& translation, const quaternion& rotation = quaternion::Identity )
        {
            BoneTransform transform = _pose.getBoneTransform( bone );
            transform._translation  = translation;
            transform._rotation     = rotation;
            _pose.setBoneTransform( bone, transform );
            refreshModel();
        }

        /** @brief 본 하나의 로컬 스케일을 정합니다 — 체형 비율이 거는 길(`BoneProportion::applyToPose`)과 같다. 자식의 로컬 이동은 그대로이고 모델 공간 길이만 늘어난다. */
        void setBoneScale( uint32 bone, const float3& scale )
        {
            BoneTransform transform = _pose.getBoneTransform( bone );
            transform._scale        = scale;
            _pose.setBoneTransform( bone, transform );
            refreshModel();
        }

        /** @brief 준비와 평가를 한 번 돌립니다. @p lodState 는 유닛의 LOD 판정입니다(기본은 등급 0 — 모든 노드가 켜진다). */
        void run( const IRigGroundQuery* pGround = nullptr, float32 deltaSeconds = 1.0f / 60.0f, const AnimationLODState& lodState = AnimationLODState{} )
        {
            RigPrepareContext prepare{};
            prepare._worldFromModel = float4x4::Identity;
            prepare._pGroundQuery   = pGround;
            prepare._deltaSeconds   = deltaSeconds;
            prepare._lodState       = lodState;
            _instance.prepare( prepare );
            _instance.evaluate( _pose, _skeleton.getParentIndices(), float4x4::Identity );
            refreshModel();
        }

        void refreshModel() { _pose.computeModelSpace( _skeleton.getParentIndices(), _models ); }

        [[nodiscard]] float3     position( uint32 bone ) const { return _models[bone].getTranslation(); }
        [[nodiscard]] quaternion rotation( uint32 bone ) const { return _models[bone].getRotationLossy(); }
        [[nodiscard]] float32    segment( uint32 from, uint32 to ) const { return ( position( to ) - position( from ) ).getLength(); }

        /** @brief 두 회전이 같으면(부호 무시) 1 에 가까운 값입니다. */
        [[nodiscard]] static float32 similarity( const quaternion& lhs, const quaternion& rhs )
        {
            return MathUtil::abs( lhs._x * rhs._x + lhs._y * rhs._y + lhs._z * rhs._z + lhs._w * rhs._w );
        }

        /** @brief @p rotation 이 돌린 @p axis 가 @p direction 과 이루는 각(도)입니다. */
        [[nodiscard]] static float32 angleToDirection( const quaternion& rotation, const float3& axis, const float3& direction )
        {
            const float3 turned = float3::transform( axis, rotation ).normalized();
            return MathUtil::acos( MathUtil::clamp( turned.dot( direction.normalized() ), -1.0f, 1.0f ) ) * MathUtil::kRadianToDegree;
        }
    };

    constexpr const utf8* kLegs     = R"(<feet><item root="hip.l" mid="knee.l" end="foot.l" /><item root="hip.r" mid="knee.r" end="foot.r" /></feet>)";
    constexpr const utf8* kArmBones = R"(<bones><item>arm</item><item>fore</item><item>hand</item><item>tip</item></bones>)";

    /** @brief 발 디딤 노드 한 줄입니다. */
    string makeFootPlacement( const utf8* pExtra )
    {
        StringBuilder<constant::buffer::kMax512> builder;
        builder.appendFormat( R"(<item type="FootPlacement" name="Feet" pelvis="pelvis" trace_up="0.5" trace_down="0.5" max_pelvis_drop="0.3" max_raise="0.2" %#>%#</item>)", pExtra, kLegs );
        return builder.toString();
    }

    /** @brief 보폭 워핑 노드 한 줄입니다(배율 0.5 ~ 1.5, 골반 내림 0.3). */
    string makeStride()
    {
        StringBuilder<constant::buffer::kMax512> builder;
        builder.appendFormat( R"(<item type="StrideWarping" name="Stride" pelvis="pelvis" min_scale="0.5" max_scale="1.5" max_pelvis_drop="0.3">%#</item>)", kLegs );
        return builder.toString();
    }

    /** @brief 팔 사슬 하나의 전신 IK 노드 한 줄입니다(팔 뒤에 @p pExtraChain 을 잇습니다). */
    string makeFullBody( const utf8* pExtraChain = "" )
    {
        StringBuilder<constant::buffer::kMax512> builder;
        builder.appendFormat( R"(<item type="FullBodyIK" name="Body" pelvis="pelvis" pelvis_iterations="8" max_pelvis_offset="0.5" iterations="32" tolerance="0.0005"><chains><item target="Goal">%#</item>%#</chains></item>)", kArmBones, pExtraChain );
        return builder.toString();
    }
} // namespace

// 2 본 IK: 닿는 목표에 끝이 붙고, 마디 길이가 그대로이고, 끝 회전은 애니메이션 값을 지킨다.
SW_TEST_CASE_F( RigIKTest, TwoBoneReachesAndKeepsSegmentLengths )
{
    SW_REQUIRE_TRUE( load( R"(<item type="TwoBoneIK" name="Leg" root="hip.l" mid="knee.l" end="foot.l" target="Goal" />)" ) );
    const float32 thigh = segment( kHipL, kKneeL );
    const float32 shin  = segment( kKneeL, kFootL );
    setBone( kGoal, float3{ -0.2f, 0.3f, 0.3f } );
    run();

    SW_EXPECT_NEAR( ( position( kFootL ) - position( kGoal ) ).getLength(), 0.0f, 1.0e-3f );
    SW_EXPECT_NEAR( segment( kHipL, kKneeL ), thigh, 1.0e-3f );
    SW_EXPECT_NEAR( segment( kKneeL, kFootL ), shin, 1.0e-3f );
    SW_EXPECT_NEAR( similarity( rotation( kFootL ), quaternion::Identity ), 1.0f, 1.0e-3f );
    SW_EXPECT_NEAR( position( kFootR )._y, 0.1f, 1.0e-4f ); // 다른 다리는 건드리지 않는다
}

// 점 대상(`point`)은 호스트 값이 없으면 노드가 쉬고, 값의 가중치만큼 애니메이션 끝 본에서 점으로 섞는다.
SW_TEST_CASE_F( RigIKTest, PointTargetBlendsByTheHostWeight )
{
    SW_REQUIRE_TRUE( load( R"(<item type="TwoBoneIK" name="Leg" root="hip.l" mid="knee.l" end="foot.l" target="Contact" />)", R"(<item name="Contact" point="true" />)" ) );
    const float3 animated = position( kFootL );
    run();
    SW_EXPECT_NEAR( ( position( kFootL ) - animated ).getLength(), 0.0f, 1.0e-4f );

    RigTargetValue value{};
    value._bValid         = SW_TRUE;
    value._pose._position = animated + float3{ 0.0f, 0.2f, 0.2f };
    value._weight         = 0.5f;
    _instance.setExternalTarget( 3, value );
    run();
    SW_EXPECT_NEAR( ( position( kFootL ) - ( animated + float3{ 0.0f, 0.1f, 0.1f } ) ).getLength(), 0.0f, 1.0e-3f );
}

// LOD 등급이 `max_lod` 를 넘으면 노드 가중치가 페이드로 내려가 끝에 꺼지고(평가하지 않는다), 다시 켜지면 지금 값에서 이어 오른다. 기본 등급(0)은 켠 그대로다.
SW_TEST_CASE_F( RigIKTest, NodeFadesOutAboveMaxLODAndBackIn )
{
    SW_REQUIRE_TRUE( load( R"(<item type="TwoBoneIK" name="Leg" root="hip.l" mid="knee.l" end="foot.l" target="Goal" max_lod="0" />)" ) );
    AnimationLODState nearState{};
    nearState._nodeFade        = Duration::fromMilliseconds( 200 );
    AnimationLODState farState = nearState;
    farState._lodGrade         = 1;
    setBone( kGoal, float3{ -0.2f, 0.3f, 0.3f } );
    run( nullptr, 0.05f, nearState );
    SW_EXPECT_NEAR( _instance.getNodeLODWeight( 0 ), 1.0f, 0.0f );
    SW_EXPECT_NEAR( ( position( kFootL ) - position( kGoal ) ).getLength(), 0.0f, 1.0e-3f );

    run( nullptr, 0.05f, farState );
    run( nullptr, 0.05f, farState );
    SW_EXPECT_NEAR( _instance.getNodeLODWeight( 0 ), 0.5f, 1.0e-5f );
    SW_EXPECT_NEAR( _instance.computeNodeWeight( 0 ), 0.5f, 1.0e-5f );
    run( nullptr, 0.05f, nearState ); // 도중에 다시 켠다 — 0.5 에서 이어 오른다
    SW_EXPECT_NEAR( _instance.getNodeLODWeight( 0 ), 0.75f, 1.0e-5f );

    run( nullptr, 1.0f, farState );
    SW_EXPECT_NEAR( _instance.getNodeLODWeight( 0 ), 0.0f, 0.0f );
    SW_EXPECT_FALSE( _instance.canWritePose() );
    const uint64 evaluationCount = RigInstanceTestAccess::getEvaluationCount( _instance );
    _pose.setToReference( _skeleton );
    refreshModel();
    run( nullptr, 0.05f, farState );
    SW_EXPECT_EQUAL( evaluationCount, RigInstanceTestAccess::getEvaluationCount( _instance ) ); // 꺼진 노드는 비용이 없다
    SW_EXPECT_NEAR( position( kFootL )._y, 0.1f, 1.0e-4f );                   // 포즈를 건드리지 않았다

    run( nullptr, 0.05f, nearState );
    SW_EXPECT_NEAR( _instance.getNodeLODWeight( 0 ), 0.25f, 1.0e-5f );
    SW_EXPECT_TRUE( _instance.canWritePose() );
}

// 닿지 않는 목표로는 다리가 늘어나지 않고 그쪽으로 뻗는다.
SW_TEST_CASE_F( RigIKTest, TwoBoneDoesNotStretchToAFarGoal )
{
    SW_REQUIRE_TRUE( load( R"(<item type="TwoBoneIK" name="Leg" root="hip.l" mid="knee.l" end="foot.l" target="Goal" />)" ) );
    const float32 length = segment( kHipL, kKneeL ) + segment( kKneeL, kFootL );
    setBone( kGoal, float3{ -0.2f, -3.0f, 0.0f } );
    run();

    SW_EXPECT_TRUE( segment( kHipL, kFootL ) <= length + 1.0e-3f );
    SW_EXPECT_TRUE( segment( kHipL, kFootL ) > length * 0.98f );
    SW_EXPECT_NEAR( position( kFootL )._x, -0.2f, 1.0e-2f );
    SW_EXPECT_NEAR( position( kFootL )._z, 0.0f, 5.0e-2f );
}

// 2 본 IK 의 출력 `reach_error`: 준비 단계가 지난 평가의 끝 ↔ 목표 거리를 옮겨 둔다 — 닿으면 0, 닿지 않으면 루트 ↔ 목표 거리에서 사슬 길이를 뺀 만큼이다.
SW_TEST_CASE_F( RigIKTest, TwoBonePublishesReachErrorAfterThePrepare )
{
    SW_REQUIRE_TRUE( load( R"(<item type="TwoBoneIK" name="Leg" root="hip.l" mid="knee.l" end="foot.l" target="Goal" />)" ) );
    const float32 length = segment( kHipL, kKneeL ) + segment( kKneeL, kFootL );
    setBone( kGoal, float3{ -0.2f, 0.3f, 0.3f } );
    run();
    run();
    float32 value = 1.0f;
    SW_REQUIRE_TRUE( _instance.tryGetNodeOutputValue( hashed_string( "Leg" ), hashed_string( "reach_error" ), value ) );
    SW_EXPECT_NEAR( value, 0.0f, 1.0e-3f );

    const float3 farGoal{ -0.2f, -3.0f, 0.0f };
    _pose.setToReference( _skeleton );
    refreshModel();
    setBone( kGoal, farGoal );
    const float32 expected = ( farGoal - position( kHipL ) ).getLength() - length;
    run();
    run();
    SW_REQUIRE_TRUE( _instance.tryGetNodeOutputValue( hashed_string( "Leg" ), hashed_string( "reach_error" ), value ) );
    SW_EXPECT_NEAR( value, expected, 1.0e-2f );
    SW_EXPECT_FALSE( _instance.tryGetNodeOutputValue( hashed_string( "Leg" ), hashed_string( "pelvis_offset" ), value ) );
}

// 2 본 IK 의 출력 `length_ratio`: 체형이 본 스케일로 사슬에 준 길이 비다(1인칭 시점 총을 그만큼 당긴다). 평가 전에는 1 이고,
// 클립이 실은 뼈 길이 차이는 체형이 아니라 1 이다(음성 대조 — 발 디딤 `FootPlacementIgnoresClipBoneLengths` 와 같은 재기).
SW_TEST_CASE_F( RigIKTest, TwoBonePublishesTheShapeLengthRatio )
{
    SW_REQUIRE_TRUE( load( R"(<item type="TwoBoneIK" name="Leg" root="hip.l" mid="knee.l" end="foot.l" target="Goal" />)" ) );
    float32 value = 0.0f;
    SW_REQUIRE_TRUE( _instance.tryGetNodeOutputValue( hashed_string( "Leg" ), hashed_string( "length_ratio" ), value ) );
    SW_EXPECT_EQUAL( 1.0f, value );

    for ( uint32 frame = 0; frame < 2; ++frame ) // 애니메이션이 프레임마다 새 포즈를 내고, 출력은 다음 준비가 옮긴다
    {
        _pose.setToReference( _skeleton );
        setBoneScale( kHipL, float3{ 0.94f, 0.94f, 0.94f } ); // 무릎 · 발목의 로컬 이동은 그대로 — 두 마디가 모두 0.94 배다
        setBone( kGoal, float3{ -0.2f, 0.3f, 0.3f } );
        run();
    }
    SW_REQUIRE_TRUE( _instance.tryGetNodeOutputValue( hashed_string( "Leg" ), hashed_string( "length_ratio" ), value ) );
    SW_EXPECT_NEAR( value, 0.94f, 1.0e-3f );

    for ( uint32 frame = 0; frame < 2; ++frame )
    {
        _pose.setToReference( _skeleton );
        setBone( kKneeL, float3{ 0.0f, -0.54f, 0.024f } );
        setBone( kFootL, float3{ 0.0f, -0.54f, -0.024f } );
        setBone( kGoal, float3{ -0.2f, 0.3f, 0.3f } );
        run();
    }
    SW_REQUIRE_TRUE( _instance.tryGetNodeOutputValue( hashed_string( "Leg" ), hashed_string( "length_ratio" ), value ) );
    SW_EXPECT_NEAR( value, 1.0f, 1.0e-4f );
}

// 극점 대상이 무릎이 굽는 쪽을 정한다.
SW_TEST_CASE_F( RigIKTest, PoleChoosesTheKneeSide )
{
    SW_REQUIRE_TRUE( load( R"(<item type="TwoBoneIK" name="Leg" root="hip.l" mid="knee.l" end="foot.l" target="Goal" pole="Pole" />)" ) );
    setBone( kGoal, float3{ -0.2f, 0.4f, 0.0f } );
    setBone( kPole, float3{ -0.2f, 0.7f, 2.0f } );
    run();
    SW_EXPECT_TRUE( position( kKneeL )._z > 0.05f );
    SW_EXPECT_NEAR( ( position( kFootL ) - position( kGoal ) ).getLength(), 0.0f, 1.0e-3f );

    _pose.setToReference( _skeleton );
    setBone( kGoal, float3{ -0.2f, 0.4f, 0.0f } );
    setBone( kPole, float3{ -0.2f, 0.7f, -2.0f } );
    run();
    SW_EXPECT_TRUE( position( kKneeL )._z < -0.05f );
}

// match_rotation 은 끝 회전을 대상 회전으로 맞추고, keep_end_rotation 을 끄면 IK 가 돌린 그대로 둔다.
SW_TEST_CASE_F( RigIKTest, TwoBoneEndRotationParams )
{
    const quaternion goalRotation = quaternion::makeFromAxisAngle( float3{ 0.0f, 1.0f, 0.0f }, 1.0f );
    SW_REQUIRE_TRUE( load( R"(<item type="TwoBoneIK" name="Leg" root="hip.l" mid="knee.l" end="foot.l" target="Goal" match_rotation="true" />)" ) );
    setBone( kGoal, float3{ -0.2f, 0.3f, 0.3f }, goalRotation );
    run();
    SW_EXPECT_NEAR( similarity( rotation( kFootL ), goalRotation ), 1.0f, 1.0e-3f );

    RigIKTest free;
    SW_REQUIRE_TRUE( free.load( R"(<item type="TwoBoneIK" name="Leg" root="hip.l" mid="knee.l" end="foot.l" target="Goal" keep_end_rotation="false" />)" ) );
    free.setBone( kGoal, float3{ -0.2f, 0.3f, 0.3f } );
    free.run();
    SW_EXPECT_TRUE( similarity( free.rotation( kFootL ), quaternion::Identity ) < 0.999f );
}

// 풀이 칸(`RigLimbSolveParams`): `bend_direction` 은 레퍼런스 포즈의 모델 공간 방향이고, 뒤로 조금 꺾인 무릎도 그쪽으로 굽힌다(적지 않으면 꺾인 쪽을 따른다).
// `soft_ratio` 는 사슬 길이만큼 떨어진 목표에서 다리를 다 펴지 않는다. 발 디딤도 같은 칸을 받는다.
SW_TEST_CASE_F( RigIKTest, TwoBoneSolveParamsChooseTheBendSideAndSoftenTheReach )
{
    const float3 backBentKnee{ 0.0f, -0.45f, -0.002f };
    const float3 backBentFoot{ 0.0f, -0.45f, 0.002f };
    const float3 goal{ -0.2f, 0.4f, 0.0f }; // 엉덩에서 0.6 m — 굽혀야 닿는다
    SW_REQUIRE_TRUE( load( R"(<item type="TwoBoneIK" name="Leg" root="hip.l" mid="knee.l" end="foot.l" target="Goal" bend_direction="0,0,1" />)" ) );
    setBone( kKneeL, backBentKnee );
    setBone( kFootL, backBentFoot );
    setBone( kGoal, goal );
    run();
    SW_EXPECT_TRUE( position( kKneeL )._z > 0.05f );
    SW_EXPECT_NEAR( ( position( kFootL ) - goal ).getLength(), 0.0f, 1.0e-3f );

    RigIKTest plain;
    SW_REQUIRE_TRUE( plain.load( R"(<item type="TwoBoneIK" name="Leg" root="hip.l" mid="knee.l" end="foot.l" target="Goal" />)" ) );
    plain.setBone( kKneeL, backBentKnee );
    plain.setBone( kFootL, backBentFoot );
    plain.setBone( kGoal, goal );
    plain.run();
    SW_EXPECT_TRUE( plain.position( kKneeL )._z < -0.05f );

    // 깊게 굽은 다리(마디 0.45 m 둘, 엉덩 ↔ 발 0.72 m)를 사슬 길이만큼 떨어진 목표로 편다.
    RigIKTest soft;
    SW_REQUIRE_TRUE( soft.load( R"(<item type="TwoBoneIK" name="Leg" root="hip.l" mid="knee.l" end="foot.l" target="Goal" soft_ratio="0.8" />)" ) );
    soft.setBone( kKneeL, float3{ 0.0f, -0.36f, 0.27f } );
    soft.setBone( kFootL, float3{ 0.0f, -0.36f, -0.27f } );
    const float32 length = soft.segment( kHipL, kKneeL ) + soft.segment( kKneeL, kFootL );
    soft.setBone( kGoal, soft.position( kHipL ) + float3{ 0.0f, -length, 0.0f } );
    soft.run();
    // 누른 거리 = 0.8 L + 0.2 L × ( 1 - 1 / e ) ≈ 0.926 L
    SW_EXPECT_NEAR( soft.segment( kHipL, kFootL ), length * 0.9264f, length * 0.01f );

    // 발 디딤도 같은 칸을 받는다. 평지에서는 목표가 애니메이션 발 자리라 곧게 선 다리를 누르지 않는다.
    RigIKTest feet;
    SW_REQUIRE_TRUE( feet.load( makeFootPlacement( R"(interp_speed="0" bend_direction="0,0,1" soft_ratio="0.9")" ) ) );
    FakeRigGround ground;
    feet.run( &ground );
    SW_EXPECT_NEAR( feet.position( kFootL )._y, 0.1f, 1.0e-3f );
}

// 가중치는 결과를 애니메이션 쪽으로 섞고, 0 이면 평가가 포즈를 바꿀 수 없다.
SW_TEST_CASE_F( RigIKTest, NodeWeightBlendsTheResult )
{
    SW_REQUIRE_TRUE( load( R"(<item type="TwoBoneIK" name="Leg" weight="0.5" root="hip.l" mid="knee.l" end="foot.l" target="Goal" />)" ) );
    const float3 goal{ -0.2f, 0.3f, 0.5f };
    setBone( kGoal, goal );
    const float32 before = ( position( kFootL ) - goal ).getLength();
    run();
    const float32 after = ( position( kFootL ) - goal ).getLength();
    SW_EXPECT_TRUE( after > 0.02f );
    SW_EXPECT_TRUE( after < before );

    RigIKTest off;
    SW_REQUIRE_TRUE( off.load( R"(<item type="TwoBoneIK" name="Leg" weight="0" root="hip.l" mid="knee.l" end="foot.l" target="Goal" />)" ) );
    off.setBone( kGoal, goal );
    off.run();
    SW_EXPECT_FALSE( off._instance.canWritePose() );
    SW_EXPECT_NEAR( off.position( kFootL )._y, 0.1f, 1.0e-4f );
}

// FABRIK · CCD 는 닿는 목표에 끝을 붙이고 마디 길이를 지킨다.
SW_TEST_CASE( RigIKChainTest, ChainsReachAndKeepSegmentLengths )
{
    for ( const utf8* pType : { "FABRIKChain", "CCDChain" } )
    {
        RigIKTest                                fixture;
        StringBuilder<constant::buffer::kMax512> xml;
        xml.appendFormat( R"(<item type="%#" name="Arm" target="Goal" iterations="64" tolerance="0.0005">%#</item>)", pType, kArmBones );
        SW_REQUIRE_TRUE( fixture.load( xml.view() ) );
        const float32 foreLength = fixture.segment( kFore, kHand );
        const float3  goal{ 0.3f, 1.7f, 0.2f };
        fixture.setBone( kGoal, goal );
        fixture.run();
        SW_EXPECT_TRUE( ( fixture.position( kTip ) - goal ).getLength() < 5.0e-3f );
        SW_EXPECT_NEAR( fixture.segment( kFore, kHand ), foreLength, 1.0e-3f );
        SW_EXPECT_NEAR( fixture.position( kArm )._y, 1.5f, 1.0e-4f ); // 사슬 뿌리는 그 자리다
    }
}

// 닿지 않는 목표에는 사슬이 늘어나지 않고 그쪽으로 뻗는다.
SW_TEST_CASE( RigIKChainTest, ChainsDoNotStretch )
{
    for ( const utf8* pType : { "FABRIKChain", "CCDChain" } )
    {
        RigIKTest                                fixture;
        StringBuilder<constant::buffer::kMax512> xml;
        xml.appendFormat( R"(<item type="%#" name="Arm" target="Goal" iterations="64">%#</item>)", pType, kArmBones );
        SW_REQUIRE_TRUE( fixture.load( xml.view() ) );
        fixture.setBone( kGoal, float3{ 3.0f, 1.5f, 0.0f } );
        fixture.run();
        SW_EXPECT_TRUE( fixture.segment( kArm, kTip ) <= 0.8f + 1.0e-3f );
        SW_EXPECT_TRUE( fixture.position( kTip )._x > 0.7f );
    }
}

// 관절 제한: 한 관절의 원뿔을 넘지 않고, 사슬 밖 본의 제한은 묶을 때 오류다.
SW_TEST_CASE_F( RigIKTest, ChainLimitsHoldAndForeignBoneFails )
{
    StringBuilder<constant::buffer::kMax512> xml;
    xml.appendFormat( R"(<item type="CCDChain" name="Arm" target="Goal" iterations="32">%#<limits><item bone="arm" type="Cone" swing_degrees="10" /></limits></item>)", kArmBones );
    SW_REQUIRE_TRUE( load( xml.view() ) );
    setBone( kGoal, float3{ 0.7f, 1.5f, 0.0f } );
    run();
    SW_EXPECT_TRUE( angleToDirection( rotation( kArm ), float3{ 0.0f, 1.0f, 0.0f }, float3{ 0.0f, 1.0f, 0.0f } ) <= 10.5f );

    SW_EXPECT_LOG( "RigIKNodes.RigLimitBoneNot" );
    SW_EXPECT_LOG( "RigInstance.RigNodeCouldNot" );
    RigIKTest                                foreign;
    StringBuilder<constant::buffer::kMax512> foreignXML;
    foreignXML.appendFormat( R"(<item type="CCDChain" name="Arm" target="Goal">%#<limits><item bone="pelvis" type="Cone" swing_degrees="10" /></limits></item>)", kArmBones );
    SW_EXPECT_FALSE( foreign.load( foreignXML.view() ) );
    SW_EXPECT_FALSE( foreign._instance.isInitialized() );
}

// 조준: 축이 목표를 향하고, 상한이 있으면 애니메이션 방향에서 그 각까지만 돈다. 목표가 제자리면 그대로다.
SW_TEST_CASE_F( RigIKTest, AimPointsTheAxisWithinTheLimit )
{
    SW_REQUIRE_TRUE( load( R"(<item type="Aim" name="Aim" bone="hand" target="Goal" aim_axis="0,0,1" />)" ) );
    const float3 handPosition = position( kHand );
    setBone( kGoal, handPosition + float3{ 1.0f, 0.0f, 0.0f } );
    run();
    SW_EXPECT_TRUE( angleToDirection( rotation( kHand ), float3{ 0.0f, 0.0f, 1.0f }, float3{ 1.0f, 0.0f, 0.0f } ) < 0.5f );
    SW_EXPECT_NEAR( ( position( kHand ) - handPosition ).getLength(), 0.0f, 1.0e-4f );

    RigIKTest limited;
    SW_REQUIRE_TRUE( limited.load( R"(<item type="Aim" name="Aim" bone="hand" target="Goal" aim_axis="0,0,1" max_degrees="30" />)" ) );
    limited.setBone( kGoal, handPosition + float3{ 1.0f, 0.0f, 0.0f } );
    limited.run();
    SW_EXPECT_NEAR( angleToDirection( limited.rotation( kHand ), float3{ 0.0f, 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 1.0f } ), 30.0f, 0.5f );

    RigIKTest sameSpot;
    SW_REQUIRE_TRUE( sameSpot.load( R"(<item type="Aim" name="Aim" bone="hand" target="Goal" />)" ) );
    sameSpot.setBone( kGoal, handPosition );
    sameSpot.run();
    SW_EXPECT_NEAR( similarity( sameSpot.rotation( kHand ), quaternion::Identity ), 1.0f, 1.0e-4f );
}

// 조상 사슬은 몫만큼 돌아 조준을 나눠 받고, 끝은 여전히 목표를 향한다.
SW_TEST_CASE_F( RigIKTest, AimChainSharesTheTurn )
{
    SW_REQUIRE_TRUE( load( R"(<item type="Aim" name="Aim" bone="hand" target="Goal" aim_axis="0,0,1"><chain><item bone="arm" weight="0.5" /></chain></item>)" ) );
    const float3 goal = position( kHand ) + float3{ 2.0f, 0.0f, 0.0f };
    setBone( kGoal, goal );
    run();

    SW_EXPECT_TRUE( similarity( rotation( kArm ), quaternion::Identity ) < 0.99f ); // 팔도 돌았다
    const float3 toGoal = goal - position( kHand );
    SW_EXPECT_TRUE( angleToDirection( rotation( kHand ), float3{ 0.0f, 0.0f, 1.0f }, toGoal ) < 5.0f );
}

// 사슬 본마다 상한: 팔은 자기 상한(10 도)까지만 돌고, 남은 회전은 끝 본이 받아 여전히 목표를 향한다.
SW_TEST_CASE_F( RigIKTest, AimChainBoneStopsAtItsOwnLimit )
{
    SW_REQUIRE_TRUE( load( R"(<item type="Aim" name="Aim" bone="hand" target="Goal" aim_axis="0,0,1"><chain><item bone="arm" weight="1" max_degrees="10" /></chain></item>)" ) );
    const float3 goal = position( kHand ) + float3{ 2.0f, 0.0f, 0.0f };
    setBone( kGoal, goal );
    run();

    SW_EXPECT_NEAR( angleToDirection( rotation( kArm ), float3{ 0.0f, 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 1.0f } ), 10.0f, 0.5f );
    const float3 toGoal = goal - position( kHand );
    SW_EXPECT_TRUE( angleToDirection( rotation( kHand ), float3{ 0.0f, 0.0f, 1.0f }, toGoal ) < 1.0f );
}

// 모델 공간 조준 축: 레퍼런스에서 요 90 도 돈 본도 데이터의 +Z(모델 앞)를 본 로컬로 바꿔 쓴다 — 조준 뒤 그 축이 목표(+X)를 향한다.
SW_TEST_CASE_F( RigIKTest, AimAxisInModelSpaceFollowsTheReferencePose )
{
    BoneTransform turned{};
    turned._translation  = float3{ 0.0f, 1.5f, 0.0f };
    turned._rotation     = quaternion::makeFromYawPitchRoll( float3{ 0.0f, MathUtil::kPi * 0.5f, 0.0f } );
    const uint32 kTurned = static_cast<uint32>( _skeleton.getBoneCount() );
    (void)_skeleton.addBone( hashed_string( "turned" ), kRoot, turned );
    _pose.setToReference( _skeleton );
    refreshModel();
    SW_REQUIRE_TRUE( load( R"(<item type="Aim" name="Look" bone="turned" target="Goal" aim_axis="0,0,1" aim_axis_in_model="true" />)" ) );
    setBone( kGoal, position( kTurned ) + float3{ 1.0f, 0.0f, 0.0f } );
    run();

    const float3 localAxis = float3::transform( float3{ 0.0f, 0.0f, 1.0f }, turned._rotation.inverse() );
    SW_EXPECT_TRUE( angleToDirection( rotation( kTurned ), localAxis, float3{ 1.0f, 0.0f, 0.0f } ) < 0.5f );
}

// 조준 오프셋: 본 원점이 아니라 오프셋 점(눈)에서 조준 축으로 나간 선이 목표를 지난다. 오프셋이 없으면 가까운 목표에서 그 선이 목표를 비껴간다.
SW_TEST_CASE_F( RigIKTest, AimOffsetSendsTheLineFromTheOffsetPointThroughTheTarget )
{
    const float3 eyeOffset{ 0.0f, 0.1f, 0.0f };
    const float3 aimAxis{ 0.0f, 0.0f, 1.0f };
    const float3 goal = position( kHand ) + float3{ 0.3f, 0.0f, 0.4f }; // 0.5 m 앞 — 가까운 목표
    // 오프셋 점에서 조준 축으로 나간 선과 목표 사이의 거리입니다.
    const auto measureMiss = [&]( const float3& handPosition, const quaternion& handRotation )
    {
        const float3  eye       = handPosition + float3::transform( eyeOffset, handRotation );
        const float3  direction = float3::transform( aimAxis, handRotation ).normalized();
        const float3  toGoal    = goal - eye;
        const float32 along     = toGoal.dot( direction );
        return along > 0.0f ? ( toGoal - direction * along ).getLength() : toGoal.getLength();
    };

    SW_REQUIRE_TRUE( load( R"(<item type="Aim" name="Aim" bone="hand" target="Goal" aim_axis="0,0,1" offset="0,0.1,0" />)" ) );
    setBone( kGoal, goal );
    run();
    SW_EXPECT_NEAR( measureMiss( position( kHand ), rotation( kHand ) ), 0.0f, 1.0e-3f );

    RigIKTest plain;
    SW_REQUIRE_TRUE( plain.load( R"(<item type="Aim" name="Aim" bone="hand" target="Goal" aim_axis="0,0,1" />)" ) );
    plain.setBone( kGoal, goal );
    plain.run();
    SW_EXPECT_TRUE( measureMiss( plain.position( kHand ), plain.rotation( kHand ) ) > 0.05f );
}

// 평면 리그의 조준 오프셋: 평면 밖(Z) 성분은 조준을 바꾸지 않는다.
SW_TEST_CASE( RigIKChainTest, PlanarAimIgnoresTheOffsetOutOfThePlane )
{
    const auto aimHand = []( const utf8* pOffset )
    {
        RigIKTest                                fixture;
        StringBuilder<constant::buffer::kMax512> xml;
        xml.appendFormat( R"(<RigAsset planar="true"><targets><item name="Goal" bone="goal" /></targets><nodes><item type="Aim" name="Aim" bone="hand" target="Goal" aim_axis="1,0,0" offset="%#" /></nodes></RigAsset>)", pOffset );
        shared_ptr<RigAsset> asset = make_shared<RigAsset>();
        SW_EXPECT_TRUE( asset->loadFromDetachedText( xml.view(), "planar.rig.xml" ) );
        SW_EXPECT_TRUE( fixture._instance.initialize( asset, fixture._skeleton, nullptr, "planar" ) );
        fixture.setBone( kGoal, fixture.position( kHand ) + float3{ 0.3f, 0.4f, 0.0f } );
        fixture.run();
        return fixture.rotation( kHand );
    };
    const float3 inPlane    = float3::transform( float3{ 1.0f, 0.0f, 0.0f }, aimHand( "0,0.1,0" ) );
    const float3 outOfPlane = float3::transform( float3{ 1.0f, 0.0f, 0.0f }, aimHand( "0,0.1,0.2" ) );
    SW_EXPECT_NEAR( ( inPlane - outOfPlane ).getLength(), 0.0f, 1.0e-4f );
}

// 위 축: 옆 · 위를 함께 보면 가장 짧은 회전은 본을 조준 방향 둘레로 기울인다. `up_axis` 를 적으면 그 축이 조준 방향과 모델의 위가 만드는 평면에 남는다(조준은 그대로).
SW_TEST_CASE_F( RigIKTest, AimUpAxisKeepsTheBoneUpright )
{
    const float3 goal = position( kHand ) + float3{ 1.0f, 1.0f, 1.0f };
    // 본의 위 축(+Y)이 조준 방향과 모델의 위가 만드는 평면에서 옆으로 벗어난 성분입니다.
    const auto measureLean = []( const quaternion& handRotation )
    {
        const float3 aim  = float3::transform( float3{ 0.0f, 0.0f, 1.0f }, handRotation ).normalized();
        const float3 side = aim.cross( float3{ 0.0f, 1.0f, 0.0f } ).normalized();
        return float3::transform( float3{ 0.0f, 1.0f, 0.0f }, handRotation ).dot( side );
    };

    SW_REQUIRE_TRUE( load( R"(<item type="Aim" name="Aim" bone="hand" target="Goal" aim_axis="0,0,1" up_axis="0,1,0" />)" ) );
    setBone( kGoal, goal );
    run();
    SW_EXPECT_TRUE( angleToDirection( rotation( kHand ), float3{ 0.0f, 0.0f, 1.0f }, float3{ 1.0f, 1.0f, 1.0f } ) < 0.5f );
    SW_EXPECT_NEAR( measureLean( rotation( kHand ) ), 0.0f, 1.0e-3f );
    SW_EXPECT_TRUE( float3::transform( float3{ 0.0f, 1.0f, 0.0f }, rotation( kHand ) )._y > 0.0f ); // 위 축은 위쪽 반구에 있다

    RigIKTest plain;
    SW_REQUIRE_TRUE( plain.load( R"(<item type="Aim" name="Aim" bone="hand" target="Goal" aim_axis="0,0,1" />)" ) );
    plain.setBone( kGoal, goal );
    plain.run();
    SW_EXPECT_TRUE( MathUtil::abs( measureLean( plain.rotation( kHand ) ) ) > 0.1f );
}

// 발 디딤의 출력: 준비 단계가 지난 평가의 골반 · 발 높이를 옮겨 둔다(첫 준비 전에는 0, 다음 준비부터 값). 모르는 출력 · 범위 밖 발은 false 다.
SW_TEST_CASE_F( RigIKTest, FootPlacementPublishesOffsetsAfterThePrepare )
{
    SW_REQUIRE_TRUE( load( makeFootPlacement( R"(interp_speed="0")" ) ) );
    FakeRigGround ground;
    ground._leftY  = -0.1f;
    ground._rightY = 0.05f;
    run( &ground );
    run( &ground );

    float32 value = 1.0f;
    SW_REQUIRE_TRUE( _instance.tryGetNodeOutputValue( hashed_string( "Feet" ), hashed_string( "pelvis_offset" ), value ) );
    SW_EXPECT_NEAR( value, -0.1f, 1.0e-4f );
    SW_REQUIRE_TRUE( _instance.tryGetNodeOutputValue( hashed_string( "Feet" ), hashed_string( "foot_offset_0" ), value ) );
    SW_EXPECT_NEAR( value, -0.1f, 1.0e-4f );
    SW_REQUIRE_TRUE( _instance.tryGetNodeOutputValue( hashed_string( "Feet" ), hashed_string( "foot_offset_1" ), value ) );
    SW_EXPECT_NEAR( value, 0.05f, 1.0e-4f );
    SW_REQUIRE_TRUE( _instance.tryGetNodeOutputValue( hashed_string( "Feet" ), hashed_string( "ground_hits" ), value ) );
    SW_EXPECT_NEAR( value, 2.0f, 1.0e-4f );
    SW_EXPECT_FALSE( _instance.tryGetNodeOutputValue( hashed_string( "Feet" ), hashed_string( "foot_offset_2" ), value ) );
    SW_EXPECT_FALSE( _instance.tryGetNodeOutputValue( hashed_string( "Feet" ), hashed_string( "knee_offset" ), value ) );
    SW_EXPECT_FALSE( _instance.tryGetNodeOutputValue( hashed_string( "Nobody" ), hashed_string( "pelvis_offset" ), value ) );
}

// 출력 핀 표의 이름 풀이: 번호 핀은 꼬리 전체를 수로 읽는다(결함: 마지막 한 글자만 읽어 `foot_offset_12` 가 둘째 발이 됐다). 수가 아닌 꼬리 · 표에 없는 이름은 값이 없다.
SW_TEST_CASE( RigOutputPinTest, FindReadsTheWholeElementNumber )
{
    static constexpr RigOutputPin kPins[] = {
        {     "pelvis"},
        {"foot_offset", true},
    };
    const optional<RigOutputPinRef> pelvis = RigOutputPin::find( kPins, "pelvis" );
    SW_REQUIRE_TRUE( pelvis.has_value() );
    SW_EXPECT_EQUAL( pelvis->_pin, 0u );
    const optional<RigOutputPinRef> foot = RigOutputPin::find( kPins, "foot_offset_12" );
    SW_REQUIRE_TRUE( foot.has_value() );
    SW_EXPECT_EQUAL( foot->_pin, 1u );
    SW_EXPECT_EQUAL( foot->_element, 12u );
    SW_EXPECT_FALSE( RigOutputPin::find( kPins, "foot_offset_" ).has_value() );
    SW_EXPECT_FALSE( RigOutputPin::find( kPins, "foot_offset_x" ).has_value() );
    SW_EXPECT_FALSE( RigOutputPin::find( kPins, "foot_offset" ).has_value() );
    SW_EXPECT_FALSE( RigOutputPin::find( kPins, "pelvis_0" ).has_value() );
}

// 접촉 대상 + 2 본 IK: 엉덩이에서 +Z 로 쏜 광선이 벽에 닿으면 발이 벽 앞(법선 × surface_offset)에 붙는다. 닿지 않으면 애니메이션 그대로다.
SW_TEST_CASE_F( RigIKTest, ContactTargetPutsTheEndOnTheSurface )
{
    const string wallTarget = R"(<item name="Wall" trace_from="hip.l" trace_direction="0,0,1" trace_distance="1" surface_offset="0.05" />)";
    SW_REQUIRE_TRUE( load( R"(<item type="TwoBoneIK" name="Touch" root="hip.l" mid="knee.l" end="foot.l" target="Wall" />)", wallTarget ) );
    FakeRigWallQuery wall;
    wall._wallZ = 0.5f;
    run( &wall );
    SW_EXPECT_NEAR( ( position( kFootL ) - float3{ -0.2f, 1.0f, 0.45f } ).getLength(), 0.0f, 2.0e-3f );

    RigIKTest        missing;
    FakeRigWallQuery noWall;
    noWall._bHasWall = SW_FALSE;
    SW_REQUIRE_TRUE( missing.load( R"(<item type="TwoBoneIK" name="Touch" root="hip.l" mid="knee.l" end="foot.l" target="Wall" />)", wallTarget ) );
    missing.run( &noWall );
    SW_EXPECT_NEAR( ( missing.position( kFootL ) - float3{ -0.2f, 0.1f, 0.0f } ).getLength(), 0.0f, 1.0e-4f );
}

// 접촉 가중치는 blend_speed 로 오른다: 첫 준비(0.1 초, 초당 5)에 0.5 라 발은 애니메이션 자리와 접촉점의 가운데로 간다. 놓으면 같은 속도로 내린다.
SW_TEST_CASE_F( RigIKTest, ContactTargetBlendsInAndOut )
{
    const string wallTarget = R"(<item name="Wall" trace_from="hip.l" trace_direction="0,0,1" trace_distance="1" surface_offset="0.05" blend_speed="5" />)";
    SW_REQUIRE_TRUE( load( R"(<item type="TwoBoneIK" name="Touch" root="hip.l" mid="knee.l" end="foot.l" target="Wall" />)", wallTarget ) );
    FakeRigWallQuery wall;
    run( &wall, 0.1f );
    SW_EXPECT_NEAR( _instance.getTargetWeight( 3 ), 0.5f, 1.0e-4f );
    SW_EXPECT_NEAR( ( position( kFootL ) - float3{ -0.2f, 0.55f, 0.225f } ).getLength(), 0.0f, 2.0e-3f );

    wall._bHasWall = SW_FALSE;
    _pose.setToReference( _skeleton );
    run( &wall, 0.06f );
    SW_EXPECT_NEAR( _instance.getTargetWeight( 3 ), 0.2f, 1.0e-4f ); // 마지막 접촉점으로 줄어든다
    SW_EXPECT_NEAR( _instance.getTargetWeight( 0 ), 1.0f, 1.0e-6f ); // 본 대상은 늘 1
}

// 발 디딤: 몸 입력의 눌린 깊이(눈 · 모래)만큼 발 기준면이 내려가고, 다시 걸지 않으면 다음 프레임에 돌아온다. 든 발은 헤치는 정도만큼 더 든다.
SW_TEST_CASE_F( RigIKTest, FootPlacementSinksIntoSnowAndLiftsTheSwingFoot )
{
    SW_REQUIRE_TRUE( load( makeFootPlacement( R"(interp_speed="0")" ) ) );
    const float32 restY = position( kFootL )._y;
    _instance.getBodyInput().addGroundSink( 0.15f, 0.0f );
    run();
    SW_EXPECT_NEAR( restY - 0.15f, position( kFootL )._y, 1.0e-3f );
    _pose.setToReference( _skeleton );
    run(); // 다시 걸지 않았다
    SW_EXPECT_NEAR( restY, position( kFootL )._y, 1.0e-3f );

    // 왼 다리를 굽혀 발을 든다 — 헤치는 정도 1 이면 든 높이의 두 배가 된다.
    _pose.setToReference( _skeleton );
    setBone( kHipL, float3{ -0.2f, 0.1f, 0.0f } );
    const float32 swing = position( kFootL )._y - restY;
    SW_REQUIRE_TRUE( swing > 0.05f );
    _instance.getBodyInput().addGroundSink( 0.0f, 1.0f );
    run();
    SW_EXPECT_NEAR( restY + swing * 2.0f, position( kFootL )._y, 1.0e-2f );
    SW_EXPECT_NEAR( restY, position( kFootR )._y, 1.0e-2f ); // 디딘 발은 그대로다
}

// 발 디딤: 낮은 쪽만큼 골반이 내려가고 양발이 땅 높이를 따른다. 광선은 발 위에서 아래로 쏜다.
SW_TEST_CASE_F( RigIKTest, FootPlacementFollowsTheGround )
{
    SW_REQUIRE_TRUE( load( makeFootPlacement( R"(interp_speed="0")" ) ) );
    FakeRigGround ground;
    ground._leftY  = -0.1f;
    ground._rightY = 0.05f;
    run( &ground );

    SW_EXPECT_NEAR( position( kPelvis )._y, 0.9f, 1.0e-3f );
    SW_EXPECT_NEAR( position( kFootL )._y, 0.0f, 2.0e-3f ); // 기준 발 높이 0.1 + 땅 -0.1
    SW_EXPECT_NEAR( position( kFootR )._y, 0.15f, 2.0e-3f );
    SW_EXPECT_NEAR( ground._lastOrigin._y, 0.5f, 1.0e-4f ); // 바닥 높이 + trace_up
    SW_EXPECT_NEAR( ground._lastDirection._y, -1.0f, 1.0e-4f );
    SW_EXPECT_NEAR( ground._lastMaxDistance, 1.0f, 1.0e-4f );
}

// 굽 높이(몸 입력의 발 들림): 골반과 두 발이 땅 높이 보정 위에 굽만큼 더 올라간다. 땅이 없어도 굽은 걸린다.
SW_TEST_CASE_F( RigIKTest, FootPlacementRaisesByTheHeelLift )
{
    SW_REQUIRE_TRUE( load( makeFootPlacement( R"(interp_speed="0")" ) ) );
    _instance.getBodyInput().setFootLift( 0.08f );
    FakeRigGround ground;
    ground._leftY  = -0.1f;
    ground._rightY = 0.05f;
    run( &ground );
    SW_EXPECT_NEAR( position( kPelvis )._y, 0.98f, 1.0e-3f );
    SW_EXPECT_NEAR( position( kFootL )._y, 0.08f, 2.0e-3f ); // 땅(-0.1) 위 기준 발 높이 0.1 + 굽 0.08
    SW_EXPECT_NEAR( position( kFootR )._y, 0.23f, 2.0e-3f );

    _pose.setToReference( _skeleton );
    run( nullptr );
    SW_EXPECT_NEAR( position( kPelvis )._y, 1.08f, 1.0e-3f );
    SW_EXPECT_NEAR( position( kFootL )._y, 0.18f, 2.0e-3f );
}

// 체형이 다리를 1.2 배로 늘이면(허벅지 스케일, 체형 비율이 거는 길) 디딘 발이 땅 아래로 가므로 골반을 다리 길이 비만큼 올려 발목이 레퍼런스 높이(0.1)에 선다. 발바닥 틈은 0 이다.
SW_TEST_CASE_F( RigIKTest, FootPlacementLiftsThePelvisForLongerLegs )
{
    SW_REQUIRE_TRUE( load( makeFootPlacement( R"(interp_speed="0")" ) ) );
    const auto stretchLegs = [this]()
    {
        _pose.setToReference( _skeleton );
        setBoneScale( kHipL, float3{ 1.2f, 1.2f, 1.2f } ); // 무릎 · 발목의 로컬 이동은 그대로 — 두 마디가 모두 1.2 배다
        setBoneScale( kHipR, float3{ 1.2f, 1.2f, 1.2f } );
    };
    FakeRigGround ground;
    stretchLegs();
    run( &ground );
    SW_EXPECT_NEAR( position( kPelvis )._y, 1.18f, 2.0e-3f ); // (1.2 - 1) × (엉덩 1.0 - 발목 0.1)
    SW_EXPECT_NEAR( position( kFootL )._y, 0.1f, 2.0e-3f );
    SW_EXPECT_NEAR( position( kFootR )._y, 0.1f, 2.0e-3f );
    stretchLegs();  // 애니메이션이 프레임마다 새 포즈를 낸다
    run( &ground ); // 출력은 다음 준비가 옮긴다
    float32 value = 1.0f;
    SW_REQUIRE_TRUE( _instance.tryGetNodeOutputValue( hashed_string( "Feet" ), hashed_string( "leg_lift" ), value ) );
    SW_EXPECT_NEAR( value, 0.18f, 2.0e-3f );
    // 쉬는 자세의 값(1인칭 눈높이) — 같은 비 × (레퍼런스 엉덩 1.0 - 발목 0.1)
    SW_REQUIRE_TRUE( _instance.tryGetNodeOutputValue( hashed_string( "Feet" ), hashed_string( "rest_leg_lift" ), value ) );
    SW_EXPECT_NEAR( value, 0.18f, 2.0e-3f );
    SW_REQUIRE_TRUE( _instance.tryGetNodeOutputValue( hashed_string( "Feet" ), hashed_string( "sole_gap" ), value ) );
    SW_EXPECT_NEAR( value, 0.0f, 2.0e-3f );
    SW_REQUIRE_TRUE( _instance.tryGetNodeOutputValue( hashed_string( "Feet" ), hashed_string( "sole_gap_peak" ), value ) );
    SW_EXPECT_NEAR( value, 0.0f, 2.0e-3f );
}

// 결함: 다리 길이 비를 바인드 포즈 길이로 나눠, 클립이 다른 뼈 길이를 실으면(다른 골격에서 옮긴 애니메이션) 체형이 없는 몸도 골반을 옮겼다(UBC 플레이어 5 cm).
// 클립의 로컬 뼈 길이가 바뀐 것은 체형이 아니다 — 골반을 옮기지 않는다(음성 대조: 위 테스트는 같은 길이를 스케일로 늘여 옮긴다).
SW_TEST_CASE_F( RigIKTest, FootPlacementIgnoresClipBoneLengths )
{
    SW_REQUIRE_TRUE( load( makeFootPlacement( R"(interp_speed="0")" ) ) );
    FakeRigGround ground;
    for ( uint32 frame = 0; frame < 2; ++frame ) // 출력은 다음 준비가 옮긴다
    {
        _pose.setToReference( _skeleton );
        setBone( kKneeL, float3{ 0.0f, -0.54f, 0.024f } );
        setBone( kFootL, float3{ 0.0f, -0.54f, -0.024f } );
        setBone( kKneeR, float3{ 0.0f, -0.54f, 0.024f } );
        setBone( kFootR, float3{ 0.0f, -0.54f, -0.024f } );
        run( &ground );
    }
    float32 value = 1.0f;
    SW_REQUIRE_TRUE( _instance.tryGetNodeOutputValue( hashed_string( "Feet" ), hashed_string( "leg_lift" ), value ) );
    SW_EXPECT_NEAR( value, 0.0f, 1.0e-4f );
    SW_REQUIRE_TRUE( _instance.tryGetNodeOutputValue( hashed_string( "Feet" ), hashed_string( "rest_leg_lift" ), value ) );
    SW_EXPECT_NEAR( value, 0.0f, 1.0e-4f );
}

// 발바닥 틈: 땅이 없어 발이 공중(애니메이션 그대로)이면 틈이 땅 높이 0 에서 잰 값이고, 최댓값이 그 절댓값을 지킨다.
SW_TEST_CASE_F( RigIKTest, FootPlacementReportsTheSoleGap )
{
    SW_REQUIRE_TRUE( load( makeFootPlacement( R"(interp_speed="0")" ) ) );
    FakeRigGround ground;
    ground._bHasGround = SW_FALSE;
    for ( uint32 frame = 0; frame < 2; ++frame )
    {
        _pose.setToReference( _skeleton );
        setBone( kPelvis, float3{ 0.0f, 0.95f, 0.0f } ); // 웅크려 두 발목이 0.05 아래
        run( &ground );
    }
    float32 value = 0.0f;
    SW_REQUIRE_TRUE( _instance.tryGetNodeOutputValue( hashed_string( "Feet" ), hashed_string( "sole_gap" ), value ) );
    SW_EXPECT_NEAR( value, -0.05f, 2.0e-3f );
    SW_REQUIRE_TRUE( _instance.tryGetNodeOutputValue( hashed_string( "Feet" ), hashed_string( "sole_gap_peak" ), value ) );
    SW_EXPECT_NEAR( value, 0.05f, 2.0e-3f );
}

// 땅이 없거나 쿼리가 없으면 애니메이션 그대로다.
SW_TEST_CASE_F( RigIKTest, FootPlacementWithoutGroundLeavesThePose )
{
    SW_REQUIRE_TRUE( load( makeFootPlacement( R"(interp_speed="0")" ) ) );
    FakeRigGround ground;
    ground._bHasGround = SW_FALSE;
    run( &ground );
    SW_EXPECT_NEAR( position( kPelvis )._y, 1.0f, 1.0e-4f );
    SW_EXPECT_NEAR( position( kFootL )._y, 0.1f, 1.0e-3f );

    _pose.setToReference( _skeleton );
    run( nullptr );
    SW_EXPECT_NEAR( position( kPelvis )._y, 1.0f, 1.0e-4f );
}

// 법선 없이 답한 땅은 닿은 것이 아니다 — 위쪽으로 대신해 발을 올리지 않고 오류를 남긴다(땅 결과의 법선 기본값은 0).
SW_TEST_CASE_F( RigIKTest, FootPlacementIgnoresAGroundWithoutANormal )
{
    SW_REQUIRE_TRUE( load( makeFootPlacement( R"(interp_speed="0")" ) ) );
    FakeRigGround ground;
    ground._normal = float3{};
    ground._leftY  = 0.2f;
    ground._rightY = 0.2f;
    SW_EXPECT_LOG( "Rig.GroundNormalMissing" );
    for ( uint32 frame = 0; frame < 2; ++frame ) // 출력은 다음 준비가 옮긴다
    {
        _pose.setToReference( _skeleton );
        run( &ground );
    }
    SW_EXPECT_NEAR( position( kPelvis )._y, 1.0f, 1.0e-4f );
    SW_EXPECT_NEAR( position( kFootL )._y, 0.1f, 1.0e-3f );
}

// 내림 · 올림은 상한에서 멈춘다.
SW_TEST_CASE_F( RigIKTest, FootPlacementClampsDropAndRaise )
{
    SW_REQUIRE_TRUE( load( makeFootPlacement( R"(interp_speed="0")" ) ) );
    FakeRigGround ground;
    ground._leftY  = -1.0f;
    ground._rightY = 1.0f;
    run( &ground );
    SW_EXPECT_NEAR( position( kPelvis )._y, 0.7f, 1.0e-3f );
    SW_EXPECT_NEAR( position( kFootL )._y, -0.2f, 2.0e-3f );
    SW_EXPECT_NEAR( position( kFootR )._y, 0.3f, 2.0e-3f );
}

// 첫 평가는 땅으로 바로 가고 그 뒤로 부드럽게 따라간다. reset 뒤에는 다시 바로 간다.
SW_TEST_CASE_F( RigIKTest, FootPlacementInterpolatesAfterTheFirstFrame )
{
    SW_REQUIRE_TRUE( load( makeFootPlacement( R"(interp_speed="5")" ) ) );
    FakeRigGround ground;
    ground._leftY  = -0.1f;
    ground._rightY = -0.1f;
    run( &ground, 0.1f );
    SW_EXPECT_NEAR( position( kPelvis )._y, 0.9f, 1.0e-3f );

    ground._leftY  = 0.0f;
    ground._rightY = 0.0f;
    _pose.setToReference( _skeleton );
    run( &ground, 0.1f ); // 비율 0.5 - 발은 -0.1 에서 -0.05 로, 골반은 그 발 높이를 다시 반만 따라 -0.075 로 간다
    SW_EXPECT_NEAR( position( kPelvis )._y, 0.925f, 1.0e-3f );

    _instance.reset();
    _pose.setToReference( _skeleton );
    run( &ground, 0.1f );
    SW_EXPECT_NEAR( position( kPelvis )._y, 1.0f, 1.0e-3f );
}

// 법선 맞추기는 발을 기울이되 상한까지만이다.
SW_TEST_CASE_F( RigIKTest, FootPlacementAlignsToTheNormalWithinTheLimit )
{
    SW_REQUIRE_TRUE( load( makeFootPlacement( R"(interp_speed="0" align_to_normal="true" max_align_degrees="10")" ) ) );
    FakeRigGround ground;
    ground._normal = float3{ 0.5f, 0.8660254f, 0.0f }; // 30 도
    run( &ground );
    SW_EXPECT_NEAR( angleToDirection( rotation( kFootL ), float3{ 0.0f, 1.0f, 0.0f }, float3{ 0.0f, 1.0f, 0.0f } ), 10.0f, 0.5f );
    SW_EXPECT_TRUE( float3::transform( float3{ 0.0f, 1.0f, 0.0f }, rotation( kFootL ) )._x > 0.0f );
}

// 보폭 워핑: 배율이 1 이거나 방향이 없으면 그대로이고, 이동 방향 성분만 늘린다. 발 회전은 애니메이션 값이다. 배율은 범위로 잘린다.
SW_TEST_CASE_F( RigIKTest, StrideScalesAlongTheDirectionOnly )
{
    SW_REQUIRE_TRUE( load( makeStride() ) );
    const quaternion swing        = quaternion::makeFromAxisAngle( float3{ 1.0f, 0.0f, 0.0f }, -0.3f );
    const auto       prepareSwing = [&]()
    {
        _pose.setToReference( _skeleton );
        setBone( kHipL, _pose.getBoneTransform( kHipL )._translation, swing );
    };
    prepareSwing();
    const float3     before         = position( kFootL );
    const quaternion beforeRotation = rotation( kFootL );
    SW_REQUIRE_TRUE( MathUtil::abs( before._z ) > 0.1f );

    run();
    SW_EXPECT_NEAR( ( position( kFootL ) - before ).getLength(), 0.0f, 1.0e-4f ); // 넣기 전 배율은 1

    SW_EXPECT_TRUE( _instance.setNodeControl( hashed_string( "Stride" ), hashed_string( "stride_scale" ), 1.25f ) );
    prepareSwing();
    run();
    SW_EXPECT_NEAR( position( kFootL )._z, before._z * 1.25f, 2.0e-3f );
    SW_EXPECT_NEAR( position( kFootL )._x, before._x, 2.0e-3f );
    SW_EXPECT_NEAR( similarity( rotation( kFootL ), beforeRotation ), 1.0f, 1.0e-3f );

    SW_EXPECT_TRUE( _instance.setNodeControl( hashed_string( "Stride" ), hashed_string( "stride_scale" ), 9.0f ) );
    prepareSwing();
    run();
    SW_EXPECT_NEAR( position( kFootL )._z, before._z * 1.5f, 5.0e-2f ); // 최대 1.5 에서 멈춘다(몸이 닿는 만큼)

    SW_EXPECT_TRUE( _instance.setNodeControl( hashed_string( "Stride" ), hashed_string( "direction_z" ), 0.0f ) );
    prepareSwing();
    run();
    SW_EXPECT_NEAR( ( position( kFootL ) - before ).getLength(), 0.0f, 1.0e-4f ); // 방향이 없다

    SW_EXPECT_TRUE( _instance.setNodeControl( hashed_string( "Stride" ), hashed_string( "direction_x" ), 1.0f ) );
    prepareSwing();
    run();
    SW_EXPECT_NEAR( position( kFootL )._z, before._z, 2.0e-3f ); // 옆 방향 워핑은 앞 성분을 바꾸지 않는다

    SW_EXPECT_FALSE( _instance.setNodeControl( hashed_string( "Stride" ), hashed_string( "unknown" ), 1.0f ) );
    SW_EXPECT_FALSE( _instance.setNodeControl( hashed_string( "NoNode" ), hashed_string( "stride_scale" ), 1.0f ) );
}

// 조절 값의 NaN · 무한대는 거절하고 앞 값을 지킨다. 유한하지만 제곱하면 넘치는 방향은 워핑하지 않는다 — 어느 쪽도 포즈가 NaN 이 되지 않는다.
SW_TEST_CASE_F( RigIKTest, StrideRejectsNonFiniteControls )
{
    SW_REQUIRE_TRUE( load( makeStride() ) );
    SW_EXPECT_TRUE( _instance.setNodeControl( hashed_string( "Stride" ), hashed_string( "stride_scale" ), 1.25f ) );
    SW_EXPECT_FALSE( _instance.setNodeControl( hashed_string( "Stride" ), hashed_string( "stride_scale" ), std::numeric_limits<float32>::quiet_NaN() ) );
    SW_EXPECT_FALSE( _instance.setNodeControl( hashed_string( "Stride" ), hashed_string( "direction_z" ), std::numeric_limits<float32>::infinity() ) );
    SW_EXPECT_TRUE( _instance.setNodeControl( hashed_string( "Stride" ), hashed_string( "direction_x" ), 1.0e30f ) );
    const quaternion swing = quaternion::makeFromAxisAngle( float3{ 1.0f, 0.0f, 0.0f }, -0.3f );
    setBone( kHipL, _pose.getBoneTransform( kHipL )._translation, swing );
    const float3 before = position( kFootL );
    run();
    SW_EXPECT_NEAR( ( position( kFootL ) - before ).getLength(), 0.0f, 1.0e-4f );
}

// 보폭을 늘려 다리가 닿지 않으면 골반을 내려 닿게 한다. 발 높이는 땅 그대로다.
SW_TEST_CASE_F( RigIKTest, StrideDropsThePelvisToReach )
{
    SW_REQUIRE_TRUE( load( makeStride() ) );
    SW_EXPECT_TRUE( _instance.setNodeControl( hashed_string( "Stride" ), hashed_string( "stride_scale" ), 1.25f ) );
    const quaternion swing = quaternion::makeFromAxisAngle( float3{ 1.0f, 0.0f, 0.0f }, -0.5f );
    setBone( kHipL, _pose.getBoneTransform( kHipL )._translation, swing );
    const float3 before = position( kFootL );
    run();

    SW_EXPECT_TRUE( position( kPelvis )._y < 1.0f );
    SW_EXPECT_TRUE( position( kPelvis )._y >= 0.7f - 1.0e-4f );
    SW_EXPECT_NEAR( position( kFootL )._y, before._y, 2.0e-3f );
    SW_EXPECT_NEAR( position( kFootL )._z, before._z * 1.25f, 2.0e-3f );
}

// 전신 IK: 닿는 목표면 골반은 그대로이고, 닿지 않으면 골반이 모자란 만큼 끌려가 끝이 닿는다.
SW_TEST_CASE_F( RigIKTest, FullBodyPelvisMovesOnlyWhenTheChainFallsShort )
{
    SW_REQUIRE_TRUE( load( makeFullBody() ) );
    setBone( kGoal, float3{ 0.3f, 1.7f, 0.2f } );
    run();
    SW_EXPECT_NEAR( ( position( kPelvis ) - float3{ 0.0f, 1.0f, 0.0f } ).getLength(), 0.0f, 1.0e-4f );
    SW_EXPECT_TRUE( ( position( kTip ) - position( kGoal ) ).getLength() < 5.0e-3f );

    _pose.setToReference( _skeleton );
    const float3 far{ 0.0f, 1.5f, 1.0f }; // 팔 길이 0.8 - 0.2 모자란다
    setBone( kGoal, far );
    run();
    SW_EXPECT_NEAR( position( kPelvis )._z, 0.2f, 1.0e-2f );
    SW_EXPECT_TRUE( ( position( kTip ) - far ).getLength() < 5.0e-2f );
}

// 골반은 애니메이션 위치에서 상한까지만 움직인다.
SW_TEST_CASE_F( RigIKTest, FullBodyPelvisStopsAtTheLimit )
{
    SW_REQUIRE_TRUE( load( makeFullBody() ) );
    setBone( kGoal, float3{ 0.0f, 1.5f, 5.0f } );
    run();
    SW_EXPECT_NEAR( ( position( kPelvis ) - float3{ 0.0f, 1.0f, 0.0f } ).getLength(), 0.5f, 1.0e-3f );
}

// 다른 사슬의 몫이 크면 골반이 덜 끌려간다(발이 몸을 붙잡는다).
SW_TEST_CASE( RigIKChainTest, FullBodyHeavyChainHoldsThePelvis )
{
    const float3 far{ 0.0f, 1.5f, 2.0f };
    RigIKTest    alone;
    SW_REQUIRE_TRUE( alone.load( makeFullBody() ) );
    alone.setBone( kGoal, far );
    alone.run();

    RigIKTest held;
    SW_REQUIRE_TRUE( held.load( makeFullBody( R"(<item target="Anchor" weight="20"><bones><item>hip.l</item><item>knee.l</item><item>foot.l</item></bones></item>)" ) ) );
    held.setBone( kGoal, far );
    held.setBone( kAnchor, held.position( kFootL ) );
    held.run();

    SW_EXPECT_TRUE( held.position( kPelvis )._z > 0.0f );
    SW_EXPECT_TRUE( held.position( kPelvis )._z < alone.position( kPelvis )._z );
}

// 골반 위에서 시작하는 사슬은 골반 풀이가 닿지 않아 묶을 때 오류다.
SW_TEST_CASE_F( RigIKTest, FullBodyChainMustStartBelowThePelvis )
{
    SW_EXPECT_LOG( "RigIKNodes.RigFullBodyIKChainMust" );
    SW_EXPECT_LOG( "RigInstance.RigNodeCouldNot" );
    SW_EXPECT_FALSE( load( R"(<item type="FullBodyIK" name="Body" pelvis="pelvis" max_pelvis_offset="0.5"><chains><item target="Goal"><bones><item>pelvis</item><item>arm</item></bones></item></chains></item>)" ) );

    RigIKTest other;
    SW_EXPECT_FALSE( other.load( R"(<item type="FullBodyIK" name="Body" pelvis="hip.l" max_pelvis_offset="0.5"><chains><item target="Goal"><bones><item>arm</item><item>fore</item></bones></item></chains></item>)" ) );
}

// 노드 복제는 인스턴스마다 상태를 따로 가진다 - 한 에셋을 두 유닛이 쓴다.
SW_TEST_CASE( RigIKChainTest, InstancesSharingAnAssetKeepTheirOwnState )
{
    StringBuilder<constant::buffer::kMax512> xml;
    xml.appendFormat( "<RigAsset><nodes>%#</nodes></RigAsset>", makeFootPlacement( R"(interp_speed="5")" ) );
    shared_ptr<RigAsset> asset = make_shared<RigAsset>();
    SW_REQUIRE_TRUE( asset->loadFromDetachedText( xml.view(), "shared.rig.xml" ) );

    RigIKTest first;
    RigIKTest second;
    SW_REQUIRE_TRUE( first._instance.initialize( asset, first._skeleton, nullptr, "first" ) );
    SW_REQUIRE_TRUE( second._instance.initialize( asset, second._skeleton, nullptr, "second" ) );

    FakeRigGround low;
    low._leftY  = -0.1f;
    low._rightY = -0.1f;
    first.run( &low, 0.1f );
    FakeRigGround flat;
    second.run( &flat, 0.1f ); // 첫 평가라 바로 간다 - first 의 상태를 물려받지 않는다
    SW_EXPECT_NEAR( first.position( kPelvis )._y, 0.9f, 1.0e-3f );
    SW_EXPECT_NEAR( second.position( kPelvis )._y, 1.0f, 1.0e-3f );
}

// 읽기 오류: 사슬은 두 본 이상, 다리 · 사슬 목록은 비지 않게, 배율 범위, 조준 축.
SW_TEST_CASE( RigIKChainTest, ParseRefusesBadShapes )
{
    SW_EXPECT_LOG( "Rig.Rig" );
    SW_EXPECT_LOG( "XMLFields.EmptyList" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    const auto parses = []( string_view line )
    {
        RigIKTest fixture;
        return fixture.load( line );
    };
    SW_EXPECT_FALSE( parses( R"(<item type="FABRIKChain" name="A" target="Goal"><bones><item>arm</item></bones></item>)" ) );
    SW_EXPECT_FALSE( parses( R"(<item type="FootPlacement" name="A" pelvis="pelvis" trace_up="1" trace_down="1" max_pelvis_drop="1" max_raise="1"><feet /></item>)" ) );
    {
        StringBuilder<constant::buffer::kMax512> xml;
        xml.appendFormat( R"(<item type="StrideWarping" name="A" pelvis="pelvis" min_scale="2" max_scale="1" max_pelvis_drop="0">%#</item>)", kLegs );
        SW_EXPECT_FALSE( parses( xml.view() ) );
    }
    {
        StringBuilder<constant::buffer::kMax512> xml;
        xml.appendFormat( R"(<item type="StrideWarping" name="A" pelvis="pelvis" min_scale="0" max_scale="1" max_pelvis_drop="0">%#</item>)", kLegs );
        SW_EXPECT_FALSE( parses( xml.view() ) );
    }
    SW_EXPECT_FALSE( parses( R"(<item type="Aim" name="A" bone="hand" target="Goal" aim_axis="0,0,0" />)" ) );
    SW_EXPECT_FALSE( parses( R"(<item type="Aim" name="A" bone="hand" target="Goal" aim_axis="0,0,1" up_axis="0,0,-2" />)" ) ); // 조준 축과 나란한 위 축은 아무것도 돌리지 않는다
    SW_EXPECT_FALSE( parses( R"(<item type="Aim" name="A" bone="hand" target="Goal"><chain><item bone="arm" weight="2" /></chain></item>)" ) );
    SW_EXPECT_FALSE( parses( R"(<item type="FullBodyIK" name="A" pelvis="pelvis" max_pelvis_offset="1"><chains /></item>)" ) );
    // 경첩 제한의 min 이 max 를 넘으면 오류다.
    {
        StringBuilder<constant::buffer::kMax512> xml;
        xml.appendFormat( R"(<item type="CCDChain" name="A" target="Goal">%#<limits><item bone="fore" type="Hinge" min_degrees="30" max_degrees="-30" /></limits></item>)", kArmBones );
        SW_EXPECT_FALSE( parses( xml.view() ) );
    }
    // FABRIK 사슬은 풀이의 스택 배열 상한(RigIKSolver::kMaxChainBone)을 넘는 본을 받지 않는다 — 넘으면 평가 때 IK 가 조용히 꺼지던 모양을 읽을 때 막는다.
    {
        StringBuilder<constant::buffer::kMax1024> bones;
        bones.append( "<bones>" );
        for ( uint32 index = 0; index <= RigIKSolver::kMaxChainBone; ++index )
        {
            bones.appendFormat( "<item>b%#</item>", index );
        }
        bones.append( "</bones>" );
        StringBuilder<constant::buffer::kMax1024> fabrik;
        fabrik.appendFormat( R"(<item type="FABRIKChain" name="A" target="Goal">%#</item>)", bones.view() );
        SW_EXPECT_FALSE( parses( fabrik.view() ) );
        StringBuilder<constant::buffer::kMax1024> fullBody;
        fullBody.appendFormat( R"(<item type="FullBodyIK" name="A" pelvis="pelvis" max_pelvis_offset="1"><chains><item target="Goal">%#</item></chains></item>)", bones.view() );
        SW_EXPECT_FALSE( parses( fullBody.view() ) );
    }
}

/**
 * @brief [RigIKChainTest] 중력을 덮어쓰는 스프링 사슬에서 `joints` 가 gravity 를 적지 않은 관절은 사슬 중력을 쓴다 — 관절 칸 없이 돈 사슬과 같은 자리로 처진다
 * @details 변이: `RigSpringChainNode::parse` 에서 적지 않은 관절 중력을 사슬 값 대신 0 으로 채우면 관절 중력이 0 이 되어 팔이 옆으로 처지지 않고 단언이 진다.
 */
SW_TEST_CASE( RigIKChainTest, SpringJointWithoutGravityUsesTheChainOverride )
{
    const auto simulateTip = []( const utf8* pJoints )
    {
        RigIKTest                                fixture;
        StringBuilder<constant::buffer::kMax1024> xml;
        xml.appendFormat( R"(<item type="SpringChain" name="Arm" stiffness="0" gravity="20,0,0">%#%#</item>)", kArmBones, pJoints );
        SW_EXPECT_TRUE( fixture.load( xml.view() ) );
        for ( uint32 frame = 0; frame < 30; ++frame )
        {
            fixture.run();
        }
        return fixture.position( kTip );
    };
    const float3 chainOnly = simulateTip( "" );
    const float3 withJoint = simulateTip( R"(<joints><item stiffness="0" /><item stiffness="0" /><item stiffness="0" /></joints>)" );
    SW_EXPECT_TRUE( chainOnly._x > 0.05f ); // 덮어쓴 중력(+X)으로 처졌다
    SW_EXPECT_NEAR( ( withJoint - chainOnly ).getLength(), 0.0f, 1.0e-4f );
}

// 접촉 대상 읽기 오류: 광선 길이 · 방향은 필수이고, 출처는 하나이며, 광선 칸만 적은 대상은 오류다.
SW_TEST_CASE( RigIKChainTest, ContactTargetParseRefusesBadShapes )
{
    SW_EXPECT_LOG( "RigAsset.RigTraceTargetInvalid" );
    SW_EXPECT_LOG( "RigAsset.RigTargetMustName" );
    const auto loadTarget = []( const string& target )
    {
        RigIKTest fixture;
        return fixture.load( R"(<item type="TwoBoneIK" name="T" root="hip.l" mid="knee.l" end="foot.l" target="Wall" />)", target );
    };
    SW_EXPECT_FALSE( loadTarget( R"(<item name="Wall" trace_from="hip.l" trace_direction="0,0,1" />)" ) );                                 // 길이 없음
    SW_EXPECT_FALSE( loadTarget( R"(<item name="Wall" trace_from="hip.l" trace_distance="1" />)" ) );                                      // 방향 없음
    SW_EXPECT_FALSE( loadTarget( R"(<item name="Wall" trace_from="hip.l" bone="hip.l" trace_direction="0,0,1" trace_distance="1" />)" ) ); // 출처 둘
    SW_EXPECT_FALSE( loadTarget( R"(<item name="Wall" bone="hip.l" trace_distance="1" />)" ) );                                            // 광선 칸만
    SW_EXPECT_TRUE( loadTarget( R"(<item name="Wall" trace_from="hip.l" trace_direction="0,0,1" trace_distance="1" />)" ) );
}

// 제약 노드: 읽기만이 아니라 평가한 포즈를 본다.
SW_TEST_CASE_F( RigIKTest, CopyTransformFollowsTargetPositionAndRotation )
{
    SW_REQUIRE_TRUE( load( R"(<item type="CopyTransform" name="Pin" bone="hand" target="Goal" />)" ) );
    const quaternion turn = quaternion::makeFromAxisAngle( float3{ 0.0f, 1.0f, 0.0f }, 40.0f * MathUtil::kDegreeToRadian );
    setBone( kGoal, float3{ 0.5f, 1.2f, 0.3f }, turn );
    run();
    SW_EXPECT_NEAR( ( position( kHand ) - position( kGoal ) ).getLength(), 0.0f, 1.0e-4f );
    SW_EXPECT_NEAR( similarity( rotation( kHand ), turn ), 1.0f, 1.0e-4f );
    SW_EXPECT_NEAR( segment( kHand, kTip ), 0.2f, 1.0e-4f );
}

SW_TEST_CASE( RigIKChainTest, PositionAndRotationConstraintsWriteOnlyTheirPart )
{
    const quaternion turn  = quaternion::makeFromAxisAngle( float3{ 0.0f, 1.0f, 0.0f }, 40.0f * MathUtil::kDegreeToRadian );
    const float3     place = float3{ 0.5f, 1.2f, 0.3f };

    RigIKTest moved;
    SW_REQUIRE_TRUE( moved.load( R"(<item type="Position" name="Move" bone="hand" target="Goal" />)" ) );
    moved.setBone( kGoal, place, turn );
    moved.run();
    SW_EXPECT_NEAR( ( moved.position( kHand ) - place ).getLength(), 0.0f, 1.0e-4f );
    SW_EXPECT_NEAR( RigIKTest::similarity( moved.rotation( kHand ), quaternion::Identity ), 1.0f, 1.0e-4f );

    RigIKTest turned;
    SW_REQUIRE_TRUE( turned.load( R"(<item type="Rotation" name="Turn" bone="hand" target="Goal" />)" ) );
    const float3 animated = turned.position( kHand );
    turned.setBone( kGoal, place, turn );
    turned.run();
    SW_EXPECT_NEAR( ( turned.position( kHand ) - animated ).getLength(), 0.0f, 1.0e-4f );
    SW_EXPECT_NEAR( RigIKTest::similarity( turned.rotation( kHand ), turn ), 1.0f, 1.0e-4f );
}

SW_TEST_CASE_F( RigIKTest, MaintainedOffsetMovesWithTheTarget )
{
    SW_REQUIRE_TRUE( load( R"(<item type="Position" name="Hold" bone="hand" target="Goal" maintain_offset="true" />)" ) );
    const float3 animated = position( kHand );
    run();
    SW_EXPECT_NEAR( ( position( kHand ) - animated ).getLength(), 0.0f, 1.0e-4f );
    _pose.setToReference( _skeleton );
    setBone( kGoal, float3{ 0.1f, 0.0f, 0.0f } );
    run();
    SW_EXPECT_NEAR( ( position( kHand ) - ( animated + float3{ 0.1f, 0.0f, 0.0f } ) ).getLength(), 0.0f, 1.0e-4f );
}

SW_TEST_CASE_F( RigIKTest, DistanceKeepsTheBoneInRange )
{
    SW_REQUIRE_TRUE( load( R"(<item type="Distance" name="Leash" bone="hand" target="Goal" min="0.1" max="0.5" />)" ) );
    run();
    SW_EXPECT_NEAR( segment( kGoal, kHand ), 0.5f, 1.0e-4f );
    _pose.setToReference( _skeleton );
    setBone( kGoal, float3{ 0.0f, 2.05f, 0.0f } );
    run();
    SW_EXPECT_NEAR( segment( kGoal, kHand ), 0.1f, 1.0e-4f );
    _pose.setToReference( _skeleton );
    setBone( kGoal, float3{ 0.0f, 1.8f, 0.0f } );
    run();
    SW_EXPECT_NEAR( position( kHand )._y, 2.1f, 1.0e-4f ); // 범위 안이면 그대로다
}

SW_TEST_CASE_F( RigIKTest, LimitRotationClampsEachAxis )
{
    SW_REQUIRE_TRUE( load( R"(<item type="LimitRotation" name="Wrist" bone="hand" min_degrees="-30,-30,-30" max_degrees="30,30,30" />)" ) );
    for ( const float3& axis : { float3{ 1.0f, 0.0f, 0.0f }, float3{ 0.0f, 1.0f, 0.0f }, float3{ 0.0f, 0.0f, 1.0f } } )
    {
        for ( const float32 sign : { 1.0f, -1.0f } )
        {
            _pose.setToReference( _skeleton );
            setBone( kHand, float3{ 0.0f, 0.3f, 0.0f }, quaternion::makeFromAxisAngle( axis, sign * 60.0f * MathUtil::kDegreeToRadian ) );
            run();
            SW_EXPECT_NEAR( similarity( rotation( kHand ), quaternion::makeFromAxisAngle( axis, sign * 30.0f * MathUtil::kDegreeToRadian ) ), 1.0f, 1.0e-4f );
        }
    }
}

SW_TEST_CASE_F( RigIKTest, TwistDistributionSharesTwistAndKeepsTheHand )
{
    SW_REQUIRE_TRUE( load( R"(<item type="TwistDistribution" name="Forearm" source="hand" axis="0,1,0"><bones><item bone="fore" weight="0.5" /></bones></item>)" ) );
    const float3     up       = float3{ 0.0f, 1.0f, 0.0f };
    const quaternion twist    = quaternion::makeFromAxisAngle( up, 60.0f * MathUtil::kDegreeToRadian );
    const quaternion halfTurn = quaternion::makeFromAxisAngle( up, 30.0f * MathUtil::kDegreeToRadian );
    setBone( kHand, float3{ 0.0f, 0.3f, 0.0f }, twist );
    run();
    SW_EXPECT_NEAR( similarity( rotation( kFore ), halfTurn ), 1.0f, 1.0e-4f );
    SW_EXPECT_NEAR( similarity( rotation( kHand ), twist ), 1.0f, 1.0e-4f );

    _pose.setToReference( _skeleton );
    setBone( kHand, float3{ 0.0f, 0.3f, 0.0f }, quaternion::makeFromAxisAngle( float3{ 1.0f, 0.0f, 0.0f }, 0.5f ) * twist );
    const quaternion animated = rotation( kHand );
    run();
    SW_EXPECT_NEAR( similarity( rotation( kHand ), animated ), 1.0f, 1.0e-4f ); // 휜 몫이 있어도 손의 모델 회전은 그대로다
}

SW_TEST_CASE_F( RigIKTest, ParentSwitchDoesNotPopAndSettlesOnTheNewParent )
{
    SW_REQUIRE_TRUE( load( R"(<item type="ParentSwitch" name="Holster" bone="hand" settle="0.1"><parents><item>Goal</item><item>Anchor</item></parents></item>)" ) );
    const float3 anchor{ 1.0f, 0.0f, 0.0f };
    setBone( kAnchor, anchor );
    run( nullptr, 0.2f );
    const float3 onGoal = position( kHand );

    _instance.setNodeControl( hashed_string( "Holster" ), hashed_string( "parent" ), 1.0f );
    _pose.setToReference( _skeleton );
    setBone( kAnchor, anchor );
    run( nullptr, 0.0f );
    SW_EXPECT_NEAR( ( position( kHand ) - onGoal ).getLength(), 0.0f, 1.0e-4f ); // 바꾼 순간에는 튀지 않는다

    _pose.setToReference( _skeleton );
    setBone( kAnchor, anchor );
    run( nullptr, 0.2f );
    SW_EXPECT_NEAR( ( position( kHand ) - ( onGoal + anchor ) ).getLength(), 0.0f, 1.0e-4f );
}

SW_TEST_CASE( RigIKChainTest, ScaleBoneCollapsesChildrenByWeight )
{
    RigIKTest full;
    SW_REQUIRE_TRUE( full.load( R"(<item type="ScaleBone" name="Hide" bone="hand" scale="0,0,0" />)" ) );
    full.run();
    SW_EXPECT_NEAR( full.segment( kHand, kTip ), 0.0f, 1.0e-4f );

    RigIKTest half;
    SW_REQUIRE_TRUE( half.load( R"(<item type="ScaleBone" name="Shrink" bone="hand" scale="0,0,0" weight="0.5" />)" ) );
    half.run();
    SW_EXPECT_NEAR( half.segment( kHand, kTip ), 0.1f, 1.0e-4f );
}

SW_TEST_FILE_END()
