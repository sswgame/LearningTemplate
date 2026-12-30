// ACL 코덱 — 기본 설정의 오차가 정밀도 근처에 머물고, 손실 키프레임 빼기(`_keyFrameStripThreshold`)가 블롭을 줄이되 오차를 문턱 안에 두는지 본다(nogpu).
#include "pch.h"

#include "Engine/Animation/Codec/IAnimationCodec.h"
#include "Engine/Animation/Skeletal/Skeleton.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Animation/TestPlayable.h"

SW_TEST_FILE_BEGIN( TestACLAnimationCodec )

using namespace sw;

namespace
{
    constexpr uint32  kBoneCount   = 8;
    constexpr uint32  kSampleCount = 61;
    constexpr float32 kSampleRate  = 30.0f;
    constexpr float32 kTurnRate    = 0.15f;   ///< 본마다 Z 축 각속도(rad/s)
    constexpr float32 kJitter      = 1.0e-4f; ///< 홀수 표본에만 더하는 각(rad). 본 간격 1 m 사슬의 끝에서 약 2.8 mm 다

    /**
     * @brief 사슬 스켈레톤의 원본 클립입니다 — 본마다 Z 축으로 일정한 각속도로 돌고 홀수 표본만 `kJitter` 만큼 더 돕니다.
     * @details 일정한 각속도는 이웃 키프레임의 보간으로 되살아나지만 지터는 되살아나지 않는다. 지터가 만드는 오차는 정밀도(0.1 mm)보다 커서
     *          기본 설정은 키프레임을 빼지 못하고, 문턱을 그 오차보다 크게 주면 뺀다.
     */
    AnimationRawClip makeJitterRawClip( const Skeleton& skeleton )
    {
        AnimationRawClip clip;
        clip._sampleRate       = kSampleRate;
        clip._sampleCount      = kSampleCount;
        const uint32 boneCount = skeleton.getBoneCount();
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            clip._listTrackName.push_back( skeleton.getBone( boneIndex )._name );
            clip._listTrackParent.push_back( skeleton.getBone( boneIndex )._parentIndex );
        }
        for ( uint32 sampleIndex = 0; sampleIndex < kSampleCount; ++sampleIndex )
        {
            const float32 time  = static_cast<float32>( sampleIndex ) / kSampleRate;
            const float32 angle = kTurnRate * time + ( sampleIndex % 2u == 1u ? kJitter : 0.0f );
            for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
            {
                BoneTransform transform = skeleton.getBone( boneIndex )._referencePose;
                transform._rotation     = quaternion::makeFromAxisAngle( float3{ 0.0f, 0.0f, 1.0f }, angle );
                clip._listSample.push_back( transform );
            }
        }
        return clip;
    }
} // namespace

/**
 * @brief [ACLAnimationCodecTest] 기본 설정은 오차를 정밀도 근처에 두고, 손실 키프레임 빼기 문턱을 주면 블롭이 줄고 오차는 문턱 안에 머문다
 * @details Riot 의 "오차 기준 키 줄이기" 자리를 ACL 의 키프레임 빼기가 맡는다. 문턱이 0 이면 지터까지 되살려야 하므로 키프레임이 남는다.
 */
SW_TEST_CASE( ACLAnimationCodecTest, KeyFrameStripThresholdTradesErrorForBytes )
{
    const IAnimationCodec* pCodec = AnimationCodecRegistry::findCodecByName( "acl" );
    SW_REQUIRE_TRUE( pCodec != nullptr );
    const Skeleton         skeleton = test::PlayableTestUtil::makeChainSkeleton( kBoneCount );
    const AnimationRawClip rawClip  = makeJitterRawClip( skeleton );

    const AnimationCodecSettings exact{};
    vector<uint8>                exactBytes;
    AnimationCodecStats          exactStats{};
    SW_REQUIRE_TRUE( AnimationCodecRegistry::compressAndMeasure( *pCodec, rawClip, exact, exactBytes, exactStats ) );
    SW_EXPECT_TRUE( 0 < exactStats._compressedByteCount && exactStats._compressedByteCount < exactStats._rawByteCount );
    // 표본 사이 가운데에서도 잰다 — 두 표본의 오차가 섞이므로 정밀도의 세 배까지 받는다.
    SW_EXPECT_TRUE( exactStats._maxError <= exact._precision * 3.0f );

    AnimationCodecSettings lossy{};
    lossy._keyFrameStripThreshold = 0.02f; // 지터 오차(약 2.8 mm)보다 크다
    vector<uint8>       lossyBytes;
    AnimationCodecStats lossyStats{};
    SW_REQUIRE_TRUE( AnimationCodecRegistry::compressAndMeasure( *pCodec, rawClip, lossy, lossyBytes, lossyStats ) );
    SW_EXPECT_TRUE( lossyStats._compressedByteCount < exactStats._compressedByteCount );
    SW_EXPECT_TRUE( lossyStats._maxError > exactStats._maxError );
    // 오차 측정이 뺀 키프레임이 있는 블롭을 런타임과 같은 길(`IAnimationCodec::decompressPose`)로 풀었다 — 못 풀면 오차가 `kMaxFloat` 라 여기서 진다.
    SW_EXPECT_TRUE( lossyStats._maxError <= lossy._keyFrameStripThreshold + lossy._precision );
}

SW_TEST_FILE_END()
