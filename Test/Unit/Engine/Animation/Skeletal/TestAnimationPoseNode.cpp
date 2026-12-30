// 포즈 노드 Mirror · Montage 와 스켈레톤 미러 표 — 메모리 클립 · 샘플러로 평가한다(nogpu). 그래프 글 → 노드 셋 → 평가는 애니메이터가 잇는 길과 같다.
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Animation/AnimationPlayer.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Graph/AnimationGraphAsset.h"
#include "Engine/Animation/Skeletal/IAnimationPoseNode.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Animation/Skeletal/SkeletonMirrorTable.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Animation/TestPlayable.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestAnimationPoseNode )

using namespace sw;

namespace
{
    /** @struct SkeletonMirrorTableTestAccess @brief `SkeletonMirrorTable` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SkeletonMirrorTableTestAccess
    {
        static constexpr const utf8* kLoadFromDetachedText = "loadFromDetachedText";

        static bool loadFromDetachedText( SkeletonMirrorTable& self, string_view xml, string_view sourceLabel ) { return test::ReflectedMethod<bool( string_view, string_view )>::call( self, kLoadFromDetachedText, xml, sourceLabel ); }
    };

    /** @struct AnimationPoseNodeSetTestAccess @brief `AnimationPoseNodeSet` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AnimationPoseNodeSetTestAccess
    {
        static constexpr const utf8* kListEntryField = "_listEntry";

        static uint32 getNodeCount( const AnimationPoseNodeSet& self ) { return static_cast<uint32>( test::ReflectedFieldRead::readReference<vector<AnimationPoseNodeSet::Entry>>( self, kListEntryField ).size() ); }
    };

    /** @brief 몽타주 노드가 지금 선 섹션 · 클립 시각을 칸으로 읽습니다(`PROPERTY( NoSave )` 개발 구성 칸). */
    struct MontagePoseNodeTestAccess
    {
        static constexpr const utf8* kCurrentSectionField = "_currentSection";
        static constexpr const utf8* kClipTimeField       = "_clipTime";

        static uint32  getCurrentSection( const MontagePoseNode& node ) { return test::ReflectedFieldRead::read<uint32>( node, kCurrentSectionField ); }
        static float32 getClipTime( const MontagePoseNode& node ) { return test::ReflectedFieldRead::read<float32>( node, kClipTimeField ); }
    };

    /** @brief 유닛의 미러 짝 번호 표 칸(`PROPERTY( NoSave )`)에 미러 표를 겁니다. */
    struct SkeletalMeshMirrorTestAccess
    {
        static constexpr const utf8* kMirrorBoneMapField = "_mirrorBoneMap";

        static void setMirrorTable( SkeletalMeshComponent& mesh, shared_ptr<const SkeletonMirrorTable> table )
        {
            test::ReflectedFieldRead::edit<SkeletonMirrorBoneMap>( mesh, kMirrorBoneMapField ).setTable( std::move( table ) );
        }
    };

    struct AnimationPoseNodeTestUtil
    {
        /** @brief 길이만 있는 입력 클립입니다. */
        class FixedPlayable final : public IAnimationPlayable
        {
        public:
            explicit FixedPlayable( float32 length )
                : _length{ length }
            {
            }
            float32  getPlayLength() const override { return _length; }
            LoopMode getDefaultLoopMode() const override { return LoopMode::Once; }

        private:
            float32 _length;
        };

        /** @brief 받은 시각을 적고, 정해 둔 포즈를 씁니다. */
        class RecordingSampler final : public IAnimationPoseSampler
        {
        public:
            float32 _lastTime{ -1.0f };
            Pose    _pose;

            void samplePose( const IAnimationPlayable& /*playable*/, float32 time, Pose& inoutPose ) override
            {
                _lastTime = time;
                if ( _pose.getBoneCount() == inoutPose.getBoneCount() )
                    inoutPose = _pose;
            }
        };

        /** @brief root 아래 왼팔(+X 1 m) · 오른팔(-X 1 m) · 척추(+Y 1 m)입니다. */
        static Skeleton makeArmSkeleton()
        {
            Skeleton skeleton;
            (void)skeleton.addBone( hashed_string( "root" ), -1, test::PlayableTestUtil::makeBoneTransform( float3{ 0.0f, 0.0f, 0.0f } ) );
            (void)skeleton.addBone( hashed_string( "arm_l" ), 0, test::PlayableTestUtil::makeBoneTransform( float3{ 1.0f, 0.0f, 0.0f } ) );
            (void)skeleton.addBone( hashed_string( "arm_r" ), 0, test::PlayableTestUtil::makeBoneTransform( float3{ -1.0f, 0.0f, 0.0f } ) );
            (void)skeleton.addBone( hashed_string( "spine" ), 0, test::PlayableTestUtil::makeBoneTransform( float3{ 0.0f, 1.0f, 0.0f } ) );
            return skeleton;
        }

        /** @brief 이름 하나에 길이만 있는 입력 클립 하나를 내는 클립 풀이입니다(애니메이터의 `SkeletalAnimatorComponent::GraphInstance` 자리). */
        class SingleClipSource final : public IAnimationPlayableSource
        {
        public:
            SingleClipSource( const hashed_string& name, float32 length )
                : _name{ name }
                , _clip{ length }
            {
            }
            const IAnimationPlayable* findPlayable( const hashed_string& name ) const override { return name == _name ? &_clip : nullptr; }

        private:
            hashed_string _name;
            FixedPlayable _clip;
        };

        static bool isSameRotation( const quaternion& expected, const quaternion& actual ) { return MathUtil::abs( expected.dot( actual ) ) > 0.9999f; }

        /** @brief 입력마다 정한 속도(m/s)로 X 로 가는 루트 모션을 냅니다 — 루트 모션은 걸음 구간 길이 × 속도입니다. */
        class LinearRootMotionSource final : public IAnimationRootMotionSource
        {
        public:
            const IAnimationPlayable* _pFast{ nullptr };
            float32                   _fastSpeed{ 10.0f };
            mutable uint32            _callCount{ 0 };

            BoneTransform computeRootMotion( const IAnimationPlayable& playable, const AnimationTimeStep& step ) const override
            {
                ++_callCount;
                BoneTransform delta;
                delta._translation = float3{ ( step._currentTime - step._previousTime ) * ( &playable == _pFast ? _fastSpeed : 1.0f ), 0.0f, 0.0f };
                return delta;
            }
        };

        /** @brief 받은 입력 · 시각 · 가중치를 적습니다. */
        class RecordingCurveSink final : public IAnimationCurveSink
        {
        public:
            struct Entry
            {
                const IAnimationPlayable* _pPlayable{ nullptr };
                float32                   _time{ 0.0f };
                float32                   _weight{ 0.0f };
            };
            vector<Entry> _listEntry;

            void accumulateCurves( const IAnimationPlayable& playable, float32 time, float32 weight ) override { _listEntry.push_back( Entry{ &playable, time, weight } ); }
        };

        static constexpr const utf8* kArmMirrorTable = R"(<SkeletonMirrorTable><_listPair><SkeletonMirrorPair _bone="arm_l" _mirroredBone="arm_r" /></_listPair></SkeletonMirrorTable>)";

        /** @brief 섹션 Start(0..0.5) → Loop(0.5..1, 반복, Done 이면 End) → End(1..1.5) 의 몽타주입니다. */
        static unique_ptr<IAnimationPoseNode> makeReloadMontage( const IAnimationPlayable& input )
        {
            AnimationGraphPoseNodeDef def;
            def._type = hashed_string( "Montage" );
            def._listInput.push_back( hashed_string( "Clip" ) );
            def._listSection.push_back( AnimationMontageSection{ hashed_string( "Start" ), 0.0f, hashed_string( "Loop" ), {}, {} } );
            def._listSection.push_back( AnimationMontageSection{ hashed_string( "Loop" ), 0.5f, hashed_string( "Loop" ), hashed_string( "Done" ), hashed_string( "End" ) } );
            def._listSection.push_back( AnimationMontageSection{ hashed_string( "End" ), 1.0f, {}, {}, {} } );
            const AnimationPoseNodeType* pType = engine::EngineScopeUtil::getSubsystem<AnimationPoseNodeRegistrySubsystem>().findType( def._type );
            if ( pType == nullptr || AnimationPoseNodeRegistrySubsystem::isSatisfiedBy( *pType, def, "Reload" ) == false )
                return nullptr;
            return pType->_create( vector<const IAnimationPlayable*>{ &input }, def, "Reload" );
        }

        /** @brief 이 파일의 노드가 읽는 파라미터 선언입니다(몽타주 분기 Done · 섞기 가중치 Speed — 그래프의 `<parameters>` 가 하는 일). */
        static vector<AnimationParameterEntry> makeTestParameters()
        {
            vector<AnimationParameterEntry> listDeclared( 2 );
            listDeclared[0]._name = hashed_string( "Done" );
            listDeclared[0]._type = AnimationParameterType::Bool;
            listDeclared[1]._name = hashed_string( "Speed" );
            return listDeclared;
        }
    };
    using Util = AnimationPoseNodeTestUtil;
} // namespace

/**
 * @brief [AnimationPoseNodeTest] 엔진 노드 셋(BlendPoses · Mirror · Montage)이 표에 등록돼 있다 — 그래프 XML 의 type 이름이 곧 이 이름이다
 */
SW_TEST_CASE( AnimationPoseNodeTest, EngineNodesAreRegistered )
{
    const AnimationPoseNodeRegistrySubsystem& registry = engine::EngineScopeUtil::getSubsystem<AnimationPoseNodeRegistrySubsystem>();
    for ( const utf8* pName : { "BlendPoses", "Mirror", "Montage" } )
    {
        SW_EXPECT_NOT_NULL( registry.findType( hashed_string( pName ) ) );
    }
    SW_EXPECT_EQUAL( 1u, registry.findType( hashed_string( "Mirror" ) )->_inputCount );
}

/**
 * @brief [AnimationPoseNodeTest] 몽타주는 섹션 링크를 따라 클립 시각을 옮긴다 — 반복 섹션은 돌고, 분기 파라미터가 켜지면 끝 섹션으로 가서 멈춘다
 */
SW_TEST_CASE( AnimationPoseNodeTest, MontageFollowsSectionsAndBranches )
{
    const Util::FixedPlayable      clip( 1.5f );
    unique_ptr<IAnimationPoseNode> node = Util::makeReloadMontage( clip );
    SW_REQUIRE_NOT_NULL( node.get() );
    SW_EXPECT_EQUAL( MontagePoseNode::kEndlessLength, node->getPlayLength() ); // Loop → Loop 이 돈다

    Util::RecordingSampler sampler;
    AnimationParameterSet  parameter;
    SW_REQUIRE_TRUE( parameter.declare( Util::makeTestParameters() ) );
    AnimationPoseParams params;
    params._pSampler   = &sampler;
    params._pParameter = &parameter;
    Pose pose;
    pose.resize( 1u );

    SW_REQUIRE_TRUE( node->evaluatePose( params, 0.25f, pose ) );
    SW_EXPECT_NEAR( 0.25f, sampler._lastTime, 1.0e-5f ); // Start 안
    SW_REQUIRE_TRUE( node->evaluatePose( params, 1.25f, pose ) );
    SW_EXPECT_NEAR( 0.75f, sampler._lastTime, 1.0e-5f ); // Start 0.5 + Loop 한 바퀴(0.5) 뒤 0.25
    SW_REQUIRE_TRUE( parameter.setNumberByName( hashed_string( "Done" ), 1.0f ) );
    SW_REQUIRE_TRUE( node->evaluatePose( params, 1.75f, pose ) );
    SW_EXPECT_NEAR( 1.25f, sampler._lastTime, 1.0e-5f ); // Loop 끝(0.25 남음)에서 End 로 갈라져 0.25
    SW_REQUIRE_TRUE( node->evaluatePose( params, 5.0f, pose ) );
    SW_EXPECT_NEAR( 1.5f, sampler._lastTime, 1.0e-5f ); // End 다음이 없다 — 끝에서 멈춘다
    SW_REQUIRE_TRUE( node->evaluatePose( params, 0.1f, pose ) );
    SW_EXPECT_NEAR( 0.1f, sampler._lastTime, 1.0e-5f ); // 시각이 뒤로 가면 처음부터
}

/**
 * @brief [AnimationPoseNodeTest] 포즈를 건너뛴 프레임에도 시간 단계(커브)가 섹션 커서를 옮겨, 분기를 그 프레임의 파라미터로 읽는다 — 포즈를 매 프레임 평가한 것과 같은 자리다
 * @details 커서를 포즈 평가만 옮기면 1.25 에 Done 이 꺼져 있던 것을 모르고 0.25 → 1.75 를 지금 값(켜짐)으로 걸어 Loop 첫 바퀴에서 End 로 가 1.5 에 멈춘다.
 */
SW_TEST_CASE( AnimationPoseNodeTest, MontageCursorFollowsTheTimeStepWhenThePoseIsSkipped )
{
    const Util::FixedPlayable      clip( 1.5f );
    unique_ptr<IAnimationPoseNode> node = Util::makeReloadMontage( clip );
    SW_REQUIRE_NOT_NULL( node.get() );
    Util::RecordingSampler sampler;
    AnimationParameterSet  parameter;
    SW_REQUIRE_TRUE( parameter.declare( Util::makeTestParameters() ) );
    AnimationPoseParams params;
    params._pSampler   = &sampler;
    params._pParameter = &parameter;
    Pose pose;
    pose.resize( 1u );
    Util::RecordingCurveSink sink;

    SW_REQUIRE_TRUE( node->evaluatePose( params, 0.25f, pose ) );
    node->accumulateCurves( parameter, 0.75f, 1.0f, sink ); // 포즈를 건너뛴 프레임 둘(Done 꺼짐)
    node->accumulateCurves( parameter, 1.25f, 1.0f, sink );
    SW_REQUIRE_TRUE( parameter.setNumberByName( hashed_string( "Done" ), 1.0f ) );
    SW_REQUIRE_TRUE( node->evaluatePose( params, 1.75f, pose ) );
    SW_EXPECT_NEAR( 1.25f, sampler._lastTime, 1.0e-5f ); // 두 바퀴째 Loop 끝에서 End 로 가 0.25
}

/**
 * @brief [AnimationPoseNodeTest] 반복 섹션에 아주 큰 걸음이 와도 넘는 섹션 수에 상한이 있어 경고를 남기고 멈춘다
 */
SW_TEST_CASE( AnimationPoseNodeTest, MontageLongStepStopsAtTheHopLimit )
{
    const Util::FixedPlayable      clip( 1.5f );
    unique_ptr<IAnimationPoseNode> node = Util::makeReloadMontage( clip );
    SW_REQUIRE_NOT_NULL( node.get() );
    AnimationParameterSet parameter;
    SW_REQUIRE_TRUE( parameter.declare( Util::makeTestParameters() ) );
    Util::LinearRootMotionSource source;
    AnimationTimeStep            step;
    step._previousTime = 0.0f;
    step._currentTime  = 0.5f * static_cast<float32>( MontagePoseNode::kMaxSectionsPerStep ) * 4.0f; // Loop(0.5 초)를 상한의 네 배 돈다
    SW_EXPECT_LOG( "AnimationPoseNode.MontageStepTooLong" );
    (void)node->computeRootMotion( parameter, step, source );
    SW_EXPECT_TRUE( source._callCount <= MontagePoseNode::kMaxSectionsPerStep );
}

/**
 * @brief [AnimationPoseNodeTest] 섹션이 입력 클립 끝을 지나 시작하면 노드를 만들지 않는다
 */
SW_TEST_CASE( AnimationPoseNodeTest, MontageSectionPastTheClipIsAnError )
{
    const Util::FixedPlayable shortClip( 0.8f );
    SW_EXPECT_LOG( "AnimationPoseNode.MontageSectionOutsideClip" );
    SW_EXPECT_NULL( Util::makeReloadMontage( shortClip ).get() );
}

/**
 * @brief [AnimationPoseNodeTest] 미러는 짝 본의 포즈를 축 면으로 비춰 옮긴다 — 왼팔의 Z 회전은 오른팔의 반대 회전이 되고, 레퍼런스 포즈는 그대로다
 */
SW_TEST_CASE( AnimationPoseNodeTest, MirrorSwapsPairedBonesAcrossTheAxis )
{
    const Skeleton      skeleton = Util::makeArmSkeleton();
    SkeletonMirrorTable table;
    SW_REQUIRE_TRUE( SkeletonMirrorTableTestAccess::loadFromDetachedText( table, R"(<SkeletonMirrorTable><_listPair><SkeletonMirrorPair _bone="arm_l" _mirroredBone="arm_r" /></_listPair></SkeletonMirrorTable>)", "arms" ) );
    vector<uint32> listMirrored;
    SW_REQUIRE_TRUE( table.tryMakeBoneMap( skeleton, listMirrored, "arms" ) );
    SW_REQUIRE_EQUAL( size_t{ 4 }, listMirrored.size() );
    SW_EXPECT_EQUAL( 2u, listMirrored[1] );
    SW_EXPECT_EQUAL( 3u, listMirrored[3] ); // 척추는 자기 자신

    const Util::FixedPlayable clip( 1.0f );
    const MirrorPoseNode      node( clip, CoordinateAxis::X );
    Util::RecordingSampler    sampler;
    AnimationParameterSet     parameter;
    SW_REQUIRE_TRUE( parameter.declare( Util::makeTestParameters() ) );
    AnimationPoseParams params;
    params._pSampler          = &sampler;
    params._pParameter        = &parameter;
    params._pSkeleton         = &skeleton;
    params._pListMirroredBone = &listMirrored;

    const quaternion raise = quaternion::makeFromAxisAngle( float3{ 0.0f, 0.0f, 1.0f }, 0.5f );
    sampler._pose.setToReference( skeleton );
    BoneTransform raisedArm = sampler._pose.getBoneTransform( 1u );
    raisedArm._rotation     = raise;
    sampler._pose.setBoneTransform( 1u, raisedArm );

    Pose pose;
    pose.setToReference( skeleton );
    SW_REQUIRE_TRUE( node.evaluatePose( params, 0.0f, pose ) );
    const BoneTransform left  = pose.getBoneTransform( 1u );
    const BoneTransform right = pose.getBoneTransform( 2u );
    SW_EXPECT_TRUE( Util::isSameRotation( quaternion::Identity, left._rotation ) );
    SW_EXPECT_TRUE( Util::isSameRotation( quaternion::makeFromAxisAngle( float3{ 0.0f, 0.0f, 1.0f }, -0.5f ), right._rotation ) );
    SW_EXPECT_NEAR( -1.0f, right._translation._x, 1.0e-4f );
    SW_EXPECT_NEAR( 1.0f, left._translation._x, 1.0e-4f );
    SW_EXPECT_NEAR( 1.0f, pose.getBoneTransform( 3u )._translation._y, 1.0e-4f );

    sampler._pose.setToReference( skeleton );
    SW_REQUIRE_TRUE( node.evaluatePose( params, 0.0f, pose ) );
    SW_EXPECT_TRUE( Util::isSameRotation( quaternion::Identity, pose.getBoneTransform( 2u )._rotation ) );
    SW_EXPECT_NEAR( -1.0f, pose.getBoneTransform( 2u )._translation._x, 1.0e-4f );

    params._pListMirroredBone = nullptr;
    SW_EXPECT_LOG( "AnimationPoseNode.MirrorNeedsSkeleton" );
    SW_EXPECT_FALSE( node.evaluatePose( params, 0.0f, pose ) );
}

/**
 * @brief [AnimationPoseNodeTest] 미러 노드가 아껴 둔 레퍼런스 차이는 스켈레톤의 레퍼런스가 바뀌면 다시 구한다 — 같은 노드로 다른 체형을 평가해도 새 노드와 같은 포즈다
 * @details 변이: 차이 캐시를 짝 표만으로 견주면 둘째 스켈레톤(오른팔 레퍼런스를 돌린 체형)이 첫 스켈레톤의 차이를 써서 새 노드와 다른 포즈가 나온다.
 */
SW_TEST_CASE( AnimationPoseNodeTest, MirrorRecomputesTheFrameOffsetWhenTheReferenceChanges )
{
    const Skeleton first = Util::makeArmSkeleton();
    Skeleton       second;
    (void)second.addBone( hashed_string( "root" ), -1, test::PlayableTestUtil::makeBoneTransform( float3{ 0.0f, 0.0f, 0.0f } ) );
    (void)second.addBone( hashed_string( "arm_l" ), 0, test::PlayableTestUtil::makeBoneTransform( float3{ 1.0f, 0.0f, 0.0f } ) );
    BoneTransform turnedRight = test::PlayableTestUtil::makeBoneTransform( float3{ -1.0f, 0.0f, 0.0f } );
    turnedRight._rotation     = quaternion::makeFromAxisAngle( float3{ 1.0f, 0.0f, 0.0f }, 0.7f ); // 짝의 본 축이 거울상이 아니다
    (void)second.addBone( hashed_string( "arm_r" ), 0, turnedRight );
    (void)second.addBone( hashed_string( "spine" ), 0, test::PlayableTestUtil::makeBoneTransform( float3{ 0.0f, 1.0f, 0.0f } ) );

    SkeletonMirrorTable table;
    SW_REQUIRE_TRUE( SkeletonMirrorTableTestAccess::loadFromDetachedText( table, Util::kArmMirrorTable, "arms" ) );
    vector<uint32> listMirrored;
    SW_REQUIRE_TRUE( table.tryMakeBoneMap( first, listMirrored, "arms" ) );

    const Util::FixedPlayable clip( 1.0f );
    Util::RecordingSampler    sampler;
    AnimationParameterSet     parameter;
    SW_REQUIRE_TRUE( parameter.declare( Util::makeTestParameters() ) );
    AnimationPoseParams params;
    params._pSampler          = &sampler;
    params._pParameter        = &parameter;
    params._pListMirroredBone = &listMirrored;

    const MirrorPoseNode reused( clip, CoordinateAxis::X );
    params._pSkeleton = &first;
    sampler._pose.setToReference( first );
    Pose pose;
    pose.setToReference( first );
    SW_REQUIRE_TRUE( reused.evaluatePose( params, 0.0f, pose ) );

    params._pSkeleton = &second;
    sampler._pose.setToReference( second );
    pose.setToReference( second );
    SW_REQUIRE_TRUE( reused.evaluatePose( params, 0.0f, pose ) );
    const MirrorPoseNode fresh( clip, CoordinateAxis::X );
    Pose                 expected;
    expected.setToReference( second );
    SW_REQUIRE_TRUE( fresh.evaluatePose( params, 0.0f, expected ) );
    for ( uint32 boneIndex = 0; boneIndex < second.getBoneCount(); ++boneIndex )
    {
        SW_EXPECT_TRUE( Util::isSameRotation( expected.getBoneTransform( boneIndex )._rotation, pose.getBoneTransform( boneIndex )._rotation ) );
        SW_EXPECT_NEAR( 0.0f, ( expected.getBoneTransform( boneIndex )._translation - pose.getBoneTransform( boneIndex )._translation ).getLength(), 1.0e-5f );
    }
    SW_EXPECT_TRUE( Util::isSameRotation( turnedRight._rotation, pose.getBoneTransform( 2u )._rotation ) ); // 레퍼런스를 넣으면 레퍼런스가 나온다
}

/**
 * @brief [AnimationPoseNodeTest] 짝 번호 표는 같은 자리(주소)의 스켈레톤이 다른 본 배치로 바뀌면 다시 만든다 — 핫 리로드가 같은 주소에 새 스켈레톤을 두어도 낡은 번호를 내지 않는다
 * @details 변이: `SkeletonMirrorBoneMap::find` 가 `Skeleton::getContentID` 대신 스켈레톤 주소만 견주면 둘째 `find` 가 옛 번호(arm_l 이 1)를 그대로 내 단언이 진다.
 */
SW_TEST_CASE( AnimationPoseNodeTest, MirrorBoneMapRebuildsForAReplacedSkeletonAtTheSameAddress )
{
    shared_ptr<SkeletonMirrorTable> table = make_shared<SkeletonMirrorTable>();
    SW_REQUIRE_TRUE( SkeletonMirrorTableTestAccess::loadFromDetachedText( *table, Util::kArmMirrorTable, "arms" ) );
    SkeletonMirrorBoneMap boneMap;
    boneMap.setTable( table );
    Skeleton              skeleton = Util::makeArmSkeleton();
    const vector<uint32>* pFirst   = boneMap.getOrCreateBoneMap( skeleton, "arms" );
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_EXPECT_EQUAL( 2u, ( *pFirst )[1] );

    // 같은 객체에 본 차례가 다른 스켈레톤을 담는다(척추가 앞).
    Skeleton reordered;
    (void)reordered.addBone( hashed_string( "root" ), -1, test::PlayableTestUtil::makeBoneTransform( float3{ 0.0f, 0.0f, 0.0f } ) );
    (void)reordered.addBone( hashed_string( "spine" ), 0, test::PlayableTestUtil::makeBoneTransform( float3{ 0.0f, 1.0f, 0.0f } ) );
    (void)reordered.addBone( hashed_string( "arm_l" ), 0, test::PlayableTestUtil::makeBoneTransform( float3{ 1.0f, 0.0f, 0.0f } ) );
    (void)reordered.addBone( hashed_string( "arm_r" ), 0, test::PlayableTestUtil::makeBoneTransform( float3{ -1.0f, 0.0f, 0.0f } ) );
    skeleton                     = reordered;
    const vector<uint32>* pAgain = boneMap.getOrCreateBoneMap( skeleton, "arms" );
    SW_REQUIRE_NOT_NULL( pAgain );
    SW_EXPECT_EQUAL( 1u, ( *pAgain )[1] ); // 척추는 자기 자신
    SW_EXPECT_EQUAL( 3u, ( *pAgain )[2] );
    SW_EXPECT_EQUAL( 2u, ( *pAgain )[3] );
}

/**
 * @brief [SkeletonTest] 내용 토큰은 사본이 함께 들고, 본 · 부품 여부를 바꾸면 새로 받는다 — 스켈레톤에서 지은 표가 주소 대신 이 토큰으로 낡은 것을 알아챈다
 * @details 변이: `Skeleton::addBone` 이나 `setPartial` 이 토큰을 새로 받지 않으면 바꾼 뒤의 비교가 같다고 나와 단언이 진다.
 */
SW_TEST_CASE( SkeletonTest, ContentIDFollowsCopiesAndChangesWithContent )
{
    Skeleton            skeleton = Util::makeArmSkeleton();
    const IdentityToken before   = skeleton.getContentID();
    SW_REQUIRE_TRUE( before.isValid() );
    const Skeleton copy = skeleton;
    SW_EXPECT_TRUE( copy.getContentID() == before );

    SW_REQUIRE_TRUE( skeleton.addBone( hashed_string( "hand_l" ), 1, test::PlayableTestUtil::makeBoneTransform( float3{ 1.0f, 0.0f, 0.0f } ) ).has_value() );
    const IdentityToken afterBone = skeleton.getContentID();
    SW_EXPECT_TRUE( afterBone != before );
    SW_EXPECT_TRUE( copy.getContentID() == before ); // 사본은 제 내용 그대로다
    skeleton.setPartial( true );
    SW_EXPECT_TRUE( skeleton.getContentID() != afterBone );
}

/**
 * @brief [SkeletonTest] 스켈레톤은 같은 이름의 본을 둘 받지 않는다 — 이름이 본을 찾는 열쇠라 뒤 본은 리그 · 클립 트랙에서 찾을 수 없다. 레퍼런스 모델 공간은 붙인 본만 쌓인다
 * @details 변이: `Skeleton::addBone` 의 이름 검사를 빼면 둘째 `arm_l` 이 붙고 글 읽기도 통과해 단언이 진다.
 */
SW_TEST_CASE( SkeletonTest, RejectsRepeatedBoneNames )
{
    Skeleton skeleton = Util::makeArmSkeleton();
    SW_EXPECT_FALSE( skeleton.addBone( hashed_string( "arm_l" ), 0, test::PlayableTestUtil::makeBoneTransform( float3{ 0.0f, 0.0f, 1.0f } ) ).has_value() );
    SW_EXPECT_EQUAL( 4u, skeleton.getBoneCount() );
    SW_REQUIRE_EQUAL( size_t{ 4 }, skeleton.getReferenceModel().size() );
    SW_EXPECT_NEAR( 1.0f, skeleton.getReferenceModel()[3].getTranslation()._y, 1.0e-6f );

    SW_EXPECT_LOG( "Skeleton.SkeletonBoneRejected" );
    Skeleton loaded;
    SW_EXPECT_FALSE( loaded.loadFromDetachedText( R"(<Skeleton><_listBone>
        <SkeletonBone _name="root" _parentIndex="-1"><_referencePose _translation="0,0,0" _rotation="0,0,0,1" _scale="1,1,1" /></SkeletonBone>
        <SkeletonBone _name="root" _parentIndex="0"><_referencePose _translation="0,1,0" _rotation="0,0,0,1" _scale="1,1,1" /></SkeletonBone>
        </_listBone><_listAttachment /></Skeleton>)",
                                                  "repeated.skeleton.xml" ) );
}

/**
 * @brief [AnimationPoseNodeTest] 미러 표의 없는 본 · 자기 짝 · 두 번 쓴 본은 오류다
 */
SW_TEST_CASE( AnimationPoseNodeTest, MirrorTableRejectsBadPairs )
{
    const Skeleton skeleton = Util::makeArmSkeleton();
    vector<uint32> listMirrored;
    const auto     build = [&]( const utf8* pPairs )
    {
        SkeletonMirrorTable                      table;
        StringBuilder<constant::buffer::kMax512> text;
        text.appendFormat( "<SkeletonMirrorTable><_listPair>%#</_listPair></SkeletonMirrorTable>", pPairs );
        return SkeletonMirrorTableTestAccess::loadFromDetachedText( table, text.view(), "bad" ) && table.tryMakeBoneMap( skeleton, listMirrored, "bad" );
    };
    SW_EXPECT_LOG( "SkeletonMirrorTable.UnknownBone" );
    SW_EXPECT_FALSE( build( R"(<SkeletonMirrorPair _bone="arm_l" _mirroredBone="leg_r" />)" ) );
    SW_EXPECT_LOG( "SkeletonMirrorTable.SelfPair" );
    SW_EXPECT_FALSE( build( R"(<SkeletonMirrorPair _bone="spine" _mirroredBone="spine" />)" ) );
    SW_EXPECT_LOG( "SkeletonMirrorTable.BoneInTwoPairs" );
    SW_EXPECT_FALSE( build( R"(<SkeletonMirrorPair _bone="arm_l" _mirroredBone="arm_r" /><SkeletonMirrorPair _bone="arm_l" _mirroredBone="spine" />)" ) );
    SW_EXPECT_TRUE( listMirrored.empty() );
    SW_EXPECT_EQUAL( string( "a/knight.mirrortable.xml" ), SkeletonMirrorTable::makePathForSkeleton( "a/knight/knight.skeleton.xml" ) );
}

/**
 * @brief [AnimationPoseNodeTest] 그래프의 Mirror 상태는 노드 셋을 거쳐 평가된다 — 레퍼런스 포즈는 그대로 나오고, 왼팔만 든 포즈는 오른팔이 반대로 든 포즈가 된다
 * @details 애니메이터가 잇는 길(그래프 글 → `AnimationPoseNodeSet::rebuild` → 상태 이름의 재생할 것 → `findPoseNode` → `evaluatePose`)과 짝 번호 표의 주인(`SkeletonMirrorBoneMap`)을 함께 본다.
 */
SW_TEST_CASE( AnimationPoseNodeTest, GraphMirrorStateEvaluatesThroughTheNodeSet )
{
    AnimationGraphAsset graph;
    SW_REQUIRE_TRUE( graph.loadFromDetachedText( "<AnimationGraphAsset entry=\"WaveMirrored\"><nodes><node id=\"1\" name=\"WaveMirrored\"><pose_node type=\"Mirror\" mirror_axis=\"X\"><inputs><item>Wave</item></inputs></pose_node></node></nodes></AnimationGraphAsset>" ) );
    const Util::SingleClipSource clipSource( hashed_string( "Wave" ), 1.0f );
    AnimationPoseNodeSet         poseNodes;
    SW_REQUIRE_TRUE( poseNodes.rebuild( graph, clipSource ) );
    const IAnimationPlayable* pPlayable = poseNodes.findPlayable( hashed_string( "WaveMirrored" ) );
    SW_REQUIRE_NOT_NULL( pPlayable );
    const IAnimationPoseNode* pNode = pPlayable->findPoseNode();
    SW_REQUIRE_NOT_NULL( pNode );
    SW_EXPECT_NULL( poseNodes.findNode( hashed_string( "Wave" ) ) ); // 입력 클립은 노드가 아니다

    const Skeleton                  skeleton = Util::makeArmSkeleton();
    shared_ptr<SkeletonMirrorTable> table    = make_shared<SkeletonMirrorTable>();
    SW_REQUIRE_TRUE( SkeletonMirrorTableTestAccess::loadFromDetachedText( *table, Util::kArmMirrorTable, "arms" ) );
    SkeletonMirrorBoneMap boneMap;
    boneMap.setTable( table );
    const vector<uint32>* pMirrored = boneMap.getOrCreateBoneMap( skeleton, "arms" );
    SW_REQUIRE_NOT_NULL( pMirrored );

    Util::RecordingSampler sampler;
    AnimationParameterSet  parameter;
    SW_REQUIRE_TRUE( parameter.declare( Util::makeTestParameters() ) );
    AnimationPoseParams params;
    params._pSampler          = &sampler;
    params._pParameter        = &parameter;
    params._pSkeleton         = &skeleton;
    params._pListMirroredBone = pMirrored;

    // 레퍼런스 포즈는 거울상이라 그대로다.
    sampler._pose.setToReference( skeleton );
    Pose reference;
    reference.setToReference( skeleton );
    Pose pose = reference;
    SW_REQUIRE_TRUE( pNode->evaluatePose( params, 0.0f, pose ) );
    for ( uint32 boneIndex = 0; boneIndex < skeleton.getBoneCount(); ++boneIndex )
    {
        const BoneTransform expected = reference.getBoneTransform( boneIndex );
        SW_EXPECT_TRUE( Util::isSameRotation( expected._rotation, pose.getBoneTransform( boneIndex )._rotation ) );
        SW_EXPECT_NEAR( expected._translation._x, pose.getBoneTransform( boneIndex )._translation._x, 1.0e-4f );
    }

    // 왼팔만 Z 로 든 비대칭 포즈 → 왼팔은 내려가고(오른팔의 레퍼런스가 비친 것) 오른팔이 반대 방향으로 든다.
    BoneTransform raisedArm = sampler._pose.getBoneTransform( 1u );
    raisedArm._rotation     = quaternion::makeFromAxisAngle( float3{ 0.0f, 0.0f, 1.0f }, 0.5f );
    sampler._pose.setBoneTransform( 1u, raisedArm );
    pose.setToReference( skeleton );
    SW_REQUIRE_TRUE( pNode->evaluatePose( params, 0.0f, pose ) );
    SW_EXPECT_TRUE( Util::isSameRotation( quaternion::Identity, pose.getBoneTransform( 1u )._rotation ) );
    SW_EXPECT_TRUE( Util::isSameRotation( quaternion::makeFromAxisAngle( float3{ 0.0f, 0.0f, 1.0f }, -0.5f ), pose.getBoneTransform( 2u )._rotation ) );

    // 표를 다시 읽으면(내용 토큰이 바뀐다) 짝 번호 표를 다시 만든다 — 짝이 없어진 표는 모든 본이 자기 자신이다.
    SW_REQUIRE_TRUE( SkeletonMirrorTableTestAccess::loadFromDetachedText( *table, "<SkeletonMirrorTable><_listPair></_listPair></SkeletonMirrorTable>", "arms" ) );
    pMirrored = boneMap.getOrCreateBoneMap( skeleton, "arms" );
    SW_REQUIRE_NOT_NULL( pMirrored );
    SW_EXPECT_EQUAL( 1u, ( *pMirrored )[1] );
}

/**
 * @brief [AnimationPoseNodeTest] 포즈 노드의 입력이 뒤에 적은 포즈 노드여도 노드 셋이 짓는다 — 입력이 다 지어진 노드부터 짓고, 서로를 입력으로 삼는 순환은 오류다
 * @details 변이: `rebuild` 가 적은 차례대로 한 번만 지으면 Outer 의 입력 Inner 를 아직 찾지 못해 노드 셋이 실패한다.
 */
SW_TEST_CASE( AnimationPoseNodeTest, PoseNodeInputCanBeALaterPoseNode )
{
    const Util::SingleClipSource clipSource( hashed_string( "Wave" ), 1.0f );
    AnimationGraphAsset          graph;
    SW_REQUIRE_TRUE( graph.loadFromDetachedText( "<AnimationGraphAsset entry=\"Outer\"><nodes>"
                                                 "<node id=\"1\" name=\"Outer\"><pose_node type=\"Mirror\" mirror_axis=\"X\"><inputs><item>Inner</item></inputs></pose_node></node>"
                                                 "<node id=\"2\" name=\"Inner\"><pose_node type=\"Mirror\" mirror_axis=\"X\"><inputs><item>Wave</item></inputs></pose_node></node>"
                                                 "</nodes></AnimationGraphAsset>" ) );
    AnimationPoseNodeSet poseNodes;
    SW_REQUIRE_TRUE( poseNodes.rebuild( graph, clipSource ) );
    SW_EXPECT_EQUAL( 2u, AnimationPoseNodeSetTestAccess::getNodeCount( poseNodes ) );
    SW_EXPECT_NOT_NULL( poseNodes.findNode( hashed_string( "Outer" ) ) );

    AnimationGraphAsset cycle;
    SW_REQUIRE_TRUE( cycle.loadFromDetachedText( "<AnimationGraphAsset entry=\"A\"><nodes>"
                                                 "<node id=\"1\" name=\"A\"><pose_node type=\"Mirror\" mirror_axis=\"X\"><inputs><item>B</item></inputs></pose_node></node>"
                                                 "<node id=\"2\" name=\"B\"><pose_node type=\"Mirror\" mirror_axis=\"X\"><inputs><item>A</item></inputs></pose_node></node>"
                                                 "</nodes></AnimationGraphAsset>" ) );
    SW_EXPECT_LOG( "AnimationPoseNode.PoseNodeInputNot" );
    SW_EXPECT_FALSE( poseNodes.rebuild( cycle, clipSource ) );
    SW_EXPECT_EQUAL( 0u, AnimationPoseNodeSetTestAccess::getNodeCount( poseNodes ) );
}

/**
 * @brief [AnimationPoseNodeTest] 그래프의 Montage 상태는 노드 셋의 인스턴스가 섹션 위치를 들고 플레이어 시각을 따라 섹션을 나아간다
 */
SW_TEST_CASE( AnimationPoseNodeTest, GraphMontageStateAdvancesSections )
{
    AnimationGraphAsset graph;
    SW_REQUIRE_TRUE( graph.loadFromDetachedText( "<AnimationGraphAsset entry=\"Reload\"><parameters><parameter name=\"Done\" type=\"Bool\"/></parameters><nodes><node id=\"1\" name=\"Reload\"><pose_node type=\"Montage\"><inputs><item>ReloadClip</item></inputs><sections>"
                                                 "<section name=\"Start\" start=\"0\" next=\"Loop\"/>"
                                                 "<section name=\"Loop\" start=\"0.5\" next=\"Loop\" branch_param=\"Done\" branch=\"End\"/>"
                                                 "<section name=\"End\" start=\"1\"/>"
                                                 "</sections></pose_node></node></nodes></AnimationGraphAsset>" ) );
    const Util::SingleClipSource clipSource( hashed_string( "ReloadClip" ), 1.5f );
    AnimationPoseNodeSet         poseNodes;
    SW_REQUIRE_TRUE( poseNodes.rebuild( graph, clipSource ) );
    const IAnimationPoseNode* pNode = poseNodes.findNode( hashed_string( "Reload" ) );
    SW_REQUIRE_NOT_NULL( pNode );
    const MontagePoseNode& montage = static_cast<const MontagePoseNode&>( *pNode ); // 종류 이름 "Montage" 가 만든 노드다

    Util::RecordingSampler sampler;
    AnimationParameterSet  parameter;
    SW_REQUIRE_TRUE( parameter.declare( Util::makeTestParameters() ) );
    AnimationPoseParams params;
    params._pSampler   = &sampler;
    params._pParameter = &parameter;
    Pose pose;
    pose.resize( 1u );

    // 플레이어가 프레임마다 시각을 늘려 준다 — 섹션 위치는 노드 인스턴스가 든다.
    for ( int32 timeIndex = 0; 0.1f + static_cast<float32>( timeIndex ) * 0.1f < 1.3f; ++timeIndex )
    {
        const float32 time = 0.1f + static_cast<float32>( timeIndex ) * 0.1f;
        SW_REQUIRE_TRUE( pNode->evaluatePose( params, time, pose ) );
    }
    SW_EXPECT_EQUAL( 1u, MontagePoseNodeTestAccess::getCurrentSection( montage ) ); // Loop 을 돈다
    SW_REQUIRE_TRUE( parameter.setNumberByName( hashed_string( "Done" ), 1.0f ) );
    SW_REQUIRE_TRUE( pNode->evaluatePose( params, 2.0f, pose ) );
    SW_EXPECT_EQUAL( 2u, MontagePoseNodeTestAccess::getCurrentSection( montage ) );     // 분기로 End
    SW_EXPECT_NEAR( 1.5f, MontagePoseNodeTestAccess::getClipTime( montage ), 1.0e-4f ); // 끝에서 멈춘다

    // 다시 지으면 새 인스턴스 — 섹션 위치가 처음으로 돌아간다.
    SW_REQUIRE_TRUE( poseNodes.rebuild( graph, clipSource ) );
    const MontagePoseNode& rebuilt = static_cast<const MontagePoseNode&>( *poseNodes.findNode( hashed_string( "Reload" ) ) );
    SW_EXPECT_EQUAL( 0u, MontagePoseNodeTestAccess::getCurrentSection( rebuilt ) );
    poseNodes.clear();
    SW_EXPECT_NULL( poseNodes.findNode( hashed_string( "Reload" ) ) );
}

/**
 * @brief [AnimationPoseNodeTest] 유닛은 미러 표로 스켈레톤의 짝 번호 표를 내고(애니메이터가 평가에 넘긴다), 표가 없거나 맞지 않으면 없음이다
 */
SW_TEST_CASE( AnimationPoseNodeTest, SkeletalMeshGivesTheMirrorBoneMap )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Actor" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SkeletalMeshComponent* pMesh = pObject->addComponent<SkeletalMeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setSkeleton( make_shared<Skeleton>( Util::makeArmSkeleton() ) );
    SW_EXPECT_NULL( pMesh->getOrCreateMirroredBones() ); // 표 없음

    shared_ptr<SkeletonMirrorTable> table = make_shared<SkeletonMirrorTable>();
    SW_REQUIRE_TRUE( SkeletonMirrorTableTestAccess::loadFromDetachedText( *table, Util::kArmMirrorTable, "arms" ) );
    SkeletalMeshMirrorTestAccess::setMirrorTable( *pMesh, table );
    const vector<uint32>* pMirrored = pMesh->getOrCreateMirroredBones();
    SW_REQUIRE_NOT_NULL( pMirrored );
    SW_EXPECT_EQUAL( 2u, ( *pMirrored )[1] );
    SW_EXPECT_EQUAL( 1u, ( *pMirrored )[2] );

    // 다른 스켈레톤(짝 본이 없다)으로 바꾸면 다시 만들다 오류 — 한 번만 알리고 없음이다.
    pMesh->setSkeleton( make_shared<Skeleton>( test::PlayableTestUtil::makeChainSkeleton( 2u ) ) );
    SW_EXPECT_LOG( "SkeletonMirrorTable.UnknownBone" );
    SW_EXPECT_NULL( pMesh->getOrCreateMirroredBones() );
    SW_EXPECT_NULL( pMesh->getOrCreateMirroredBones() );
}

/**
 * @brief [AnimationPoseNodeTest] 등록된 종류마다 새 노드 정의(에디터의 "노드 더하기")는 그 종류의 계약을 지키고 같은 글로 다시 읽힌다 — 저장 · 되돌리기 글이 읽히지 않는 노드를 만들지 않는다
 */
SW_TEST_CASE( AnimationPoseNodeTest, DefaultDefsSatisfyTheirContract )
{
    const AnimationPoseNodeRegistrySubsystem& registry = engine::EngineScopeUtil::getSubsystem<AnimationPoseNodeRegistrySubsystem>();
    for ( const hashed_string& typeName : registry.getTypeNames() )
    {
        AnimationGraphPoseNodeDef def;
        SW_REQUIRE_TRUE( registry.tryMakeDefaultDef( typeName, def ) );
        SW_EXPECT_TRUE( def._type == typeName );
        SW_EXPECT_TRUE( AnimationPoseNodeRegistrySubsystem::isSatisfiedBy( *registry.findType( typeName ), def, typeName.c_str() ) );

        AnimationGraphAsset graph;
        AnimationGraphNode& node = graph._listNode.emplace_back();
        node._name               = typeName.c_str();
        node._id                 = 1;
        node._poseNode           = def;
        graph._entryNode         = node._name;
        graph.declareParameter( def._weightParameter, AnimationParameterType::Float );
        for ( const AnimationMontageSection& section : def._listSection )
        {
            graph.declareParameter( section._branchParameter, AnimationParameterType::Bool );
        }
        AnimationGraphAsset reread;
        SW_EXPECT_TRUE( reread.loadFromDetachedText( graph.toXML() ) );
    }
    AnimationGraphPoseNodeDef unknown;
    SW_EXPECT_LOG( "AnimationPoseNode.PoseNodeTypeUnknown" );
    SW_EXPECT_FALSE( registry.tryMakeDefaultDef( hashed_string( "Mystery" ), unknown ) );
}

/**
 * @brief [AnimationPoseNodeTest] 포즈 노드도 루트 모션 · 커브를 낸다 — 몽타주는 섹션 링크로 끊긴 클립 구간을 잇고, 섞기는 포즈와 같은 가중치 · 위상, 비추기는 축 성분을 뒤집는다
 * @details 예전에는 포즈 노드가 루트 모션 · 커브를 내지 않아 몽타주로 도는 공격의 전진 · 발 커브가 사라졌다. 변이: 몽타주가 걸음 구간을 섹션으로 끊지 않고 플레이어 시각 그대로 물으면 첫 단언이 진다.
 */
SW_TEST_CASE( AnimationPoseNodeTest, PoseNodesExtractRootMotionAndCurves )
{
    const Util::FixedPlayable      clip( 1.5f );
    unique_ptr<IAnimationPoseNode> montage = Util::makeReloadMontage( clip );
    SW_REQUIRE_NOT_NULL( montage.get() );
    AnimationParameterSet parameter;
    SW_REQUIRE_TRUE( parameter.declare( Util::makeTestParameters() ) );
    Util::LinearRootMotionSource source;

    // 0.25 → 1.25: Start 0.25..0.5, Loop 0.5..1.0, Loop 0.5..0.75 — 클립 시각으로 1 초를 지났고 조각은 셋이다.
    AnimationTimeStep step;
    step._previousTime        = 0.25f;
    step._currentTime         = 1.25f;
    const BoneTransform delta = montage->computeRootMotion( parameter, step, source );
    SW_EXPECT_NEAR( 1.0f, delta._translation._x, 1.0e-5f );
    SW_EXPECT_EQUAL( 3u, source._callCount );
    Util::RecordingCurveSink montageSink;
    montage->accumulateCurves( parameter, 1.25f, 0.5f, montageSink );
    SW_REQUIRE_EQUAL( size_t( 1 ), montageSink._listEntry.size() );
    SW_EXPECT_NEAR( 0.75f, montageSink._listEntry[0]._time, 1.0e-5f ); // 커브도 섹션을 따른 클립 시각이다

    // 섞기: 둘째 입력(길이 2)은 같은 위상이라 구간이 두 배다 — 0.5 × 1 과 1.0 × 10 을 0.25 로 섞는다.
    const Util::FixedPlayable slow( 1.0f );
    const Util::FixedPlayable run( 2.0f );
    const BlendPosesNode      blend( slow, run, hashed_string( "Speed" ) );
    SW_REQUIRE_TRUE( parameter.setNumberByName( hashed_string( "Speed" ), 0.25f ) );
    source._pFast             = &run;
    step._previousTime        = 0.0f;
    step._currentTime         = 0.5f;
    const BoneTransform moved = blend.computeRootMotion( parameter, step, source );
    SW_EXPECT_NEAR( 0.5f * 0.75f + 10.0f * 0.25f, moved._translation._x, 1.0e-4f );
    Util::RecordingCurveSink blendSink;
    blend.accumulateCurves( parameter, 0.5f, 1.0f, blendSink );
    SW_REQUIRE_EQUAL( size_t( 2 ), blendSink._listEntry.size() );
    SW_EXPECT_NEAR( 0.75f, blendSink._listEntry[0]._weight, 1.0e-5f );
    SW_EXPECT_NEAR( 1.0f, blendSink._listEntry[1]._time, 1.0e-5f );
    SW_EXPECT_NEAR( 0.25f, blendSink._listEntry[1]._weight, 1.0e-5f );

    // 비추기(X): 이동의 X 가 뒤집힌다.
    const MirrorPoseNode mirror( slow, CoordinateAxis::X );
    SW_EXPECT_NEAR( -0.5f, mirror.computeRootMotion( parameter, step, source )._translation._x, 1.0e-5f );
}

SW_TEST_FILE_END()
