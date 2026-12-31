#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Math/DualQuaternion.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Animation/Rig/RigPoseBuffer.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Animation/Skeletal/Skeleton.h"

#include "Framework/TestCaseRegistration.h"

#include "shared/mesh/skin_palette_math.hlsli"

SW_TEST_FILE_BEGIN( TestPose )

using namespace sw;

namespace
{
    struct PoseTestUtil
    {
        static constexpr uint32  kBoneCount = 9;
        static constexpr float32 kTolerance = MathUtil::kLooseEpsilon;

        /** @brief 뿌리 하나에서 가지가 갈라지는 본 사슬입니다. */
        static void makeSkeleton( Skeleton& outSkeleton )
        {
            const utf8* const arrName[kBoneCount]   = { "b0", "b1", "b2", "b3", "b4", "b5", "b6", "b7", "b8" };
            const int32       arrParent[kBoneCount] = { -1, 0, 1, 2, 3, 1, 5, 6, 0 };
            for ( uint32 boneIndex = 0; boneIndex < kBoneCount; ++boneIndex )
            {
                SW_EXPECT_TRUE( outSkeleton.addBone( hashed_string( arrName[boneIndex] ), arrParent[boneIndex], makeTransform( boneIndex, 0.0f ) ).has_value() );
            }
        }

        static BoneTransform makeTransform( uint32 boneIndex, float32 seed )
        {
            const float32 value = static_cast<float32>( boneIndex ) * 0.3f + seed;
            BoneTransform transform{};
            transform._translation = float3{ value, 1.0f - value, 0.5f * value };
            transform._rotation    = quaternion::makeFromYawPitchRoll( float3{ value, 0.7f * value, -value } );
            transform._scale       = float3{ 1.0f + 0.1f * value, 1.0f, 1.0f + 0.05f * value };
            return transform;
        }

        static Pose makePose( float32 seed )
        {
            Pose pose;
            pose.resize( kBoneCount );
            for ( uint32 boneIndex = 0; boneIndex < kBoneCount; ++boneIndex )
            {
                pose.setBoneTransform( boneIndex, makeTransform( boneIndex, seed ) );
            }
            return pose;
        }

        /** @brief float32 로만 이뤄진 두 값의 성분이 모두 허용 오차 안인지입니다. */
        template <typename TValue>
        static bool isNear( const TValue& lhs, const TValue& rhs )
        {
            const float32* pLhs = reinterpret_cast<const float32*>( &lhs );
            const float32* pRhs = reinterpret_cast<const float32*>( &rhs );
            for ( size_t index = 0; index < sizeof( TValue ) / sizeof( float32 ); ++index )
            {
                const float32 difference = pLhs[index] - pRhs[index];
                if ( difference < -kTolerance || kTolerance < difference )
                    return false;
            }
            return true;
        }

        static void expectBone( const Pose& pose, uint32 boneIndex, const BoneTransform& expected )
        {
            const BoneTransform actual = pose.getBoneTransform( boneIndex );
            SW_EXPECT_TRUE( isNear( expected._translation, actual._translation ) );
            SW_EXPECT_TRUE( isNear( expected._rotation, actual._rotation ) );
            SW_EXPECT_TRUE( isNear( expected._scale, actual._scale ) );
        }
    };
} // namespace

/**
 * @brief [PoseTest] 레퍼런스 포즈 · 모델 공간 · 스킨 팔레트가 본마다 따로 계산한 값과 같다
 */
SW_TEST_CASE( PoseTest, ModelSpaceAndPaletteMatchPerBoneMath )
{
    Skeleton skeleton;
    PoseTestUtil::makeSkeleton( skeleton );
    Pose pose;
    pose.setToReference( skeleton );
    SW_REQUIRE_EQUAL( PoseTestUtil::kBoneCount, pose.getBoneCount() );

    vector<float4x4> listModel;
    pose.computeModelSpace( skeleton.getParentIndices(), listModel );
    vector<float4x4> listInverseBind;
    skeleton.computeReferenceInverseBinds( listInverseBind );
    vector<float4x4> listPalette;
    Pose::computeSkinPalette( listInverseBind, listModel, listPalette );
    SW_REQUIRE_EQUAL( static_cast<size_t>( PoseTestUtil::kBoneCount ), listPalette.size() );

    vector<float4x4> listExpected;
    for ( uint32 boneIndex = 0; boneIndex < PoseTestUtil::kBoneCount; ++boneIndex )
    {
        PoseTestUtil::expectBone( pose, boneIndex, skeleton.getBone( boneIndex )._referencePose );
        const int32    parentIndex = skeleton.getBone( boneIndex )._parentIndex;
        const float4x4 local       = skeleton.getBone( boneIndex )._referencePose.toMatrix();
        listExpected.push_back( parentIndex < 0 ? local : local * listExpected[static_cast<uint32>( parentIndex )] );
        SW_EXPECT_TRUE( PoseTestUtil::isNear( listExpected[boneIndex], listModel[boneIndex] ) );
        SW_EXPECT_TRUE( PoseTestUtil::isNear( listInverseBind[boneIndex] * listExpected[boneIndex], listPalette[boneIndex] ) );
    }
}

/**
 * @brief [PoseTest] 팔레트 컴퓨트(skin_palette.hlsl)의 곱과 듀얼 쿼터니언 분해가 CPU 의 `computeSkinPalette` · `DualQuaternion::fromMatrix` 와 같다
 * @details 회전의 네 갈래(대각합이 양수 · x · y · z 축이 큰 180 도 근처) · 거울 · 축마다 다른 스케일 · 0 스케일을 모두 지난다. 변이: 갈래 하나의 성분이나 거울 부호를 바꾸면 진다.
 */
SW_TEST_CASE( PoseTest, SkinPaletteShaderMathMatchesCPU )
{
    struct Sample
    {
        float3  _axis;
        float32 _degrees;
        float3  _scale;
    };
    constexpr uint32 kSampleCount              = 7u;
    const Sample     arrSample[kSampleCount]   = {
        Sample{ float3{ 0.0f, 0.0f, 1.0f },    30.0f, float3{ 1.0f, 1.0f, 1.0f } },
        Sample{ float3{ 0.96f, 0.28f, 0.0f }, 170.0f, float3{ 1.0f, 2.0f, 0.5f } },
        Sample{ float3{ 0.28f, 0.96f, 0.0f }, 170.0f, float3{ 1.5f, 1.0f, 0.7f } },
        Sample{ float3{ 0.0f, 0.28f, 0.96f }, 170.0f, float3{ 1.0f, 1.0f, 3.0f } },
        Sample{ float3{ 0.6f, 0.0f, 0.8f },    75.0f, float3{ -1.0f, 1.0f, 1.0f } },
        Sample{ float3{ 0.6f, 0.0f, 0.8f },   170.0f, float3{ 1.0f, 1.0f, -2.0f } },
        Sample{ float3{ 0.6f, 0.0f, 0.8f },    75.0f, float3{ 1.0f, 0.0f, 1.0f } }
    };
    const float4x4   inverseBind = float4x4::makeTrs( float3{ -0.4f, 1.2f, 0.3f }, quaternion::makeFromAxisAngle( float3{ 0.0f, 1.0f, 0.0f }, 0.2f ), float3{ 1.0f, 1.0f, 1.0f } );
    vector<float4x4> listInverseBind( kSampleCount * 2u, float4x4::Identity ); // 앞은 단위(표본이 그대로 분해된다), 뒤는 돌고 옮긴 역 바인드
    vector<float4x4> listModel( kSampleCount * 2u, float4x4::Identity );
    for ( uint32 index = 0; index < kSampleCount; ++index )
    {
        const Sample&  sample = arrSample[index];
        const float4x4 model  = float4x4::makeTrs( float3{ 1.0f, -2.0f, 0.5f * static_cast<float32>( index ) }, quaternion::makeFromAxisAngle( sample._axis, sample._degrees * MathUtil::kDegreeToRadian ), sample._scale );
        listModel[index]                      = model;
        listModel[kSampleCount + index]       = model;
        listInverseBind[kSampleCount + index] = inverseBind;
    }
    vector<float4x4> listPalette;
    Pose::computeSkinPalette( listInverseBind, listModel, listPalette );
    SW_REQUIRE_EQUAL( listModel.size(), listPalette.size() );
    for ( size_t index = 0; index < listPalette.size(); ++index )
    {
        float4 arrColumn[3];
        for ( uint32 column = 0; column < 3u; ++column )
        {
            const float4 model = listModel[index].getColumn( column );
            arrColumn[column]  = shadermath::SkinPaletteMath::composeColumn( listInverseBind[index].getColumn( 0 ), listInverseBind[index].getColumn( 1 ), listInverseBind[index].getColumn( 2 ),
                                                                            model._x, model._y, model._z, model._w );
            SW_EXPECT_TRUE( PoseTestUtil::isNear( listPalette[index].getColumn( column ), arrColumn[column] ) );
        }
        const shadermath::SkinDualQuaternion actual = shadermath::SkinDualQuaternion::decompose( arrColumn[0]._x, arrColumn[1]._x, arrColumn[2]._x, arrColumn[0]._y, arrColumn[1]._y, arrColumn[2]._y,
                                                                                                 arrColumn[0]._z, arrColumn[1]._z, arrColumn[2]._z, arrColumn[0]._w, arrColumn[1]._w, arrColumn[2]._w );
        float3               scale{};
        const DualQuaternion expected = DualQuaternion::fromMatrix( listPalette[index], scale );
        // q 와 -q 는 같은 변환이다. 갈래의 경계에서 부호가 갈릴 수 있어 실수부 쪽으로 맞춘다.
        const float4  expectedReal{ expected._real._x, expected._real._y, expected._real._z, expected._real._w };
        const float4  expectedDual{ expected._dual._x, expected._dual._y, expected._dual._z, expected._dual._w };
        const float32 cosine = actual._real._x * expectedReal._x + actual._real._y * expectedReal._y + actual._real._z * expectedReal._z + actual._real._w * expectedReal._w;
        const float32 sign   = cosine < 0.0f ? -1.0f : 1.0f;
        SW_EXPECT_TRUE( PoseTestUtil::isNear( expectedReal, actual._real * sign ) );
        SW_EXPECT_TRUE( PoseTestUtil::isNear( expectedDual, actual._dual * sign ) );
        SW_EXPECT_TRUE( PoseTestUtil::isNear( float4{ scale._x, scale._y, scale._z, 0.0f }, actual._scale ) );
    }
}

/**
 * @brief [PoseTest] 포즈 셋의 가중 섞기 · 제자리 섞기가 본마다 따로 계산한 값과 같다
 */
SW_TEST_CASE( PoseTest, BlendsMatchPerBoneMath )
{
    const Pose        first     = PoseTestUtil::makePose( 0.1f );
    const Pose        second    = PoseTestUtil::makePose( 2.9f ); // 첫 포즈와 반구가 갈리는 본이 섞이게 멀리 둔다
    const Pose        third     = PoseTestUtil::makePose( -1.3f );
    const Pose* const arrPose[]   = { &first, &second, &third };
    const float32     arrWeight[] = { 0.5f, 1.0f, 0.5f };
    Pose              blended;
    Pose::blendWeighted( arrPose, arrWeight, 3, blended );
    SW_REQUIRE_EQUAL( PoseTestUtil::kBoneCount, blended.getBoneCount() );

    Pose inPlace = first;
    Pose::blend( inPlace, second, 0.25f, inPlace );

    for ( uint32 boneIndex = 0; boneIndex < PoseTestUtil::kBoneCount; ++boneIndex )
    {
        BoneTransform expected{};
        expected._scale    = float3{};
        expected._rotation = quaternion{ 0.0f, 0.0f, 0.0f, 0.0f };
        for ( uint32 poseIndex = 0; poseIndex < 3; ++poseIndex )
        {
            const BoneTransform source = arrPose[poseIndex]->getBoneTransform( boneIndex );
            const float32       weight = arrWeight[poseIndex] * 0.5f; // 가중치 합이 2 다
            expected._translation += source._translation * weight;
            expected._scale += source._scale * weight;
            const bool bOpposite = first.getBoneTransform( boneIndex )._rotation.dot( source._rotation ) < 0.0f;
            expected._rotation += source._rotation * ( bOpposite ? -weight : weight );
        }
        expected._rotation = expected._rotation.normalized();
        PoseTestUtil::expectBone( blended, boneIndex, expected );
        PoseTestUtil::expectBone( inPlace, boneIndex, BoneTransform::blend( first.getBoneTransform( boneIndex ), second.getBoneTransform( boneIndex ), 0.25f ) );
    }
}

/**
 * @brief [PoseTest] 가산 포즈를 기준 포즈에 무게 1 로 얹으면 원래 포즈다
 */
SW_TEST_CASE( PoseTest, AdditiveRoundTrip )
{
    const Pose pose      = PoseTestUtil::makePose( 0.4f );
    const Pose reference = PoseTestUtil::makePose( -0.2f );
    Pose       additive;
    Pose::makeAdditive( pose, reference, additive );
    Pose restored = reference;
    restored.applyAdditive( additive, 1.0f, nullptr );
    for ( uint32 boneIndex = 0; boneIndex < PoseTestUtil::kBoneCount; ++boneIndex )
    {
        BoneTransform       expected = pose.getBoneTransform( boneIndex );
        const BoneTransform actual   = restored.getBoneTransform( boneIndex );
        if ( expected._rotation.dot( actual._rotation ) < 0.0f )
            expected._rotation = expected._rotation * -1.0f; // q 와 -q 는 같은 회전이다
        PoseTestUtil::expectBone( restored, boneIndex, expected );
    }
}

/**
 * @brief [PoseTest] 마디 비율은 그 마디의 길이 · 둘레만 바꾼다 — 굽은 관절에서도 자손 마디가 겹쳐 늘지 않고 자손의 모델 스케일은 1 이며, 리그 버퍼와 로컬 복원이 같은 값을 본다
 */
SW_TEST_CASE( PoseTest, SegmentScaleStretchesOnlyItsOwnSegment )
{
    // 어깨(0) → 팔꿈치(1) → 손(2), 마디는 +y 로 1 m. 팔꿈치를 90 도 굽힌다.
    const vector<int32> listParent{ -1, 0, 1 };
    Pose                pose;
    pose.resize( 3 );
    BoneTransform elbow{};
    elbow._translation = float3{ 0.0f, 1.0f, 0.0f };
    elbow._rotation    = quaternion::makeFromAxisAngle( float3{ 0.0f, 0.0f, 1.0f }, 90.0f * MathUtil::kDegreeToRadian );
    pose.setBoneTransform( 1, elbow );
    BoneTransform hand{};
    hand._translation = float3{ 0.0f, 1.0f, 0.0f };
    pose.setBoneTransform( 2, hand );
    pose.setSegmentScale( 0, float3{ 1.0f, 0.9f, 1.0f } );
    pose.setSegmentScale( 1, float3{ 1.0f, 0.9f, 1.0f } );

    vector<float4x4> listModel;
    pose.computeModelSpace( listParent, listModel );
    SW_EXPECT_NEAR( 0.9f, ( listModel[1].getTranslation() - listModel[0].getTranslation() ).getLength(), 1.0e-5f );
    SW_EXPECT_NEAR( 0.9f, ( listModel[2].getTranslation() - listModel[1].getTranslation() ).getLength(), 1.0e-5f );
    SW_EXPECT_NEAR( 0.9f, BoneTransform::makeFromMatrix( listModel[1] )._scale._y, 1.0e-5f );
    const float3 handScale = BoneTransform::makeFromMatrix( listModel[2] )._scale;
    SW_EXPECT_NEAR( 1.0f, handScale._x, 1.0e-5f );
    SW_EXPECT_NEAR( 1.0f, handScale._y, 1.0e-5f );
    // 자식이 놓이는 틀은 부모의 마디 비율을 뺀 것이다 — 손의 로컬을 옮길 때 팔꿈치의 0.9 가 섞이지 않는다.
    SW_EXPECT_NEAR( 1.0f, BoneTransform::makeFromMatrix( pose.computeChildFrame( 1, listModel ) )._scale._y, 1.0e-5f );
    // 끝 본에서 잰 두 마디의 길이 비(굽은 채) — 조부모가 없으면 값이 없다.
    const optional<float32> limbRatio = pose.findLimbLengthRatio( listParent, listModel, 2 );
    SW_EXPECT_NEAR( 0.9f, limbRatio.value_or( 0.0f ), 1.0e-4f );
    SW_EXPECT_FALSE( pose.findLimbLengthRatio( listParent, listModel, 1 ).has_value() );

    for ( uint32 boneIndex = 0; boneIndex < 3; ++boneIndex )
    {
        const BoneTransform restored = pose.computeLocalTransform( boneIndex, listParent, listModel );
        SW_EXPECT_TRUE( PoseTestUtil::isNear( pose.getBoneTransform( boneIndex )._translation, restored._translation ) );
        SW_EXPECT_TRUE( PoseTestUtil::isNear( float3{ 1.0f, 1.0f, 1.0f }, restored._scale ) );
    }

    RigPoseBuffer buffer;
    buffer.initialize( pose, listParent );
    SW_EXPECT_TRUE( PoseTestUtil::isNear( listModel[2].getTranslation(), buffer.getModelPosition( 2 ) ) );
    SW_EXPECT_NEAR( 0.9f, buffer.getModelScale( 1 )._y, 1.0e-5f );
    SW_EXPECT_NEAR( 1.0f, buffer.getModelScale( 2 )._y, 1.0e-5f );
    const float3 handTranslation = buffer.getLocalTranslation( 2 );
    buffer.setModelPosition( 2, buffer.getModelPosition( 2 ) ); // 같은 자리를 다시 쓰면 로컬이 그대로다
    SW_EXPECT_TRUE( PoseTestUtil::isNear( handTranslation, buffer.getLocalTranslation( 2 ) ) );

    pose.setToIdentity();
    SW_EXPECT_TRUE( pose.getSegmentScales().empty() );
}

SW_TEST_FILE_END()
