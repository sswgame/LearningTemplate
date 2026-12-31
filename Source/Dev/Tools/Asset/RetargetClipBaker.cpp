#include "pch.h"

#include "Dev/Tools/Asset/RetargetClipBaker.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Path/AbsolutePath.h"

#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Codec/IAnimationCodec.h"
#include "Engine/Animation/Retarget/PoseRetargeter.h"
#include "Engine/Animation/Retarget/RetargetProfile.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Data/Content/AssetID.h"

namespace sw
{
    namespace
    {
        /** @brief 파일 베이크의 샘플율(Hz)입니다. 임포트 규칙의 기본과 같습니다. */
        constexpr float32 kBakeSampleRate = 30.0f;

        template <typename TName>
        constexpr UnboundPrivateField kRetargetBakeField{};
        template <>
        constexpr PrivateField<&PoseRetargeter::_sourceRoot> kRetargetBakeField<struct SourceRoot>{};
        template <>
        constexpr PrivateField<&PoseRetargeter::_targetRoot> kRetargetBakeField<struct TargetRoot>{};
    } // namespace

    bool RetargetClipBaker::bakeClip( PoseRetargeter& retargeter, const AnimationClip& sourceClip, const Skeleton& sourceSkeleton, const Skeleton& targetSkeleton,
                                      const IAnimationCodec& codec, AnimationClip& outClip )
    {
        const float32 duration    = sourceClip.getPlayLength();
        const uint32  sampleCount = MathUtil::max( 2u, MathUtil::roundToIntClamped<uint32>( MathUtil::ceil( duration * kBakeSampleRate ) ) + 1u );

        AnimationRawClip raw;
        raw._sampleCount = sampleCount;
        raw._sampleRate  = ( duration > 0.0f ) ? static_cast<float32>( sampleCount - 1 ) / duration : kBakeSampleRate;
        for ( uint32 boneIndex = 0; boneIndex < targetSkeleton.getBoneCount(); ++boneIndex )
        {
            raw._listTrackName.push_back( targetSkeleton.getBone( boneIndex )._name );
            raw._listTrackParent.push_back( targetSkeleton.getBone( boneIndex )._parentIndex );
        }
        raw._listSample.reserve( static_cast<size_t>( sampleCount ) * targetSkeleton.getBoneCount() );

        vector<optional<uint32>> listTrackToBone;
        if ( sourceClip.tryMakeTrackToBoneMap( sourceSkeleton, listTrackToBone ) == false )
            return false; // 틀린 원본으로 파일을 굽지 않는다 — 까닭은 함수가 남겼다
        Pose trackPose;
        Pose sourcePose;
        Pose targetPose;
        for ( uint32 sampleIndex = 0; sampleIndex < sampleCount; ++sampleIndex )
        {
            const float32 time = MathUtil::min( static_cast<float32>( sampleIndex ) / raw._sampleRate, duration );
            sourcePose.setToReference( sourceSkeleton );
            if ( sourceClip.trySampleTracks( time, trackPose ) == false )
            {
                SW_LOG_ERROR_ID( "RetargetClipBaker.ClipNotSampled", "Retarget bake: clip '%#' could not be sampled", sourceClip.getName().c_str() );
                return false;
            }
            AnimationClip::copyTracksToPose( sourceSkeleton, trackPose, listTrackToBone, sourcePose );
            retargeter.retarget( sourcePose, targetPose );
            for ( uint32 boneIndex = 0; boneIndex < targetPose.getBoneCount(); ++boneIndex )
            {
                raw._listSample.push_back( targetPose.getBoneTransform( boneIndex ) );
            }
        }

        outClip = AnimationClip{};
        if ( outClip.compressFrom( raw, codec, AnimationCodecSettings{}, nullptr ) == false )
            return false;
        outClip.setName( sourceClip.getName() );
        outClip.setDefaultLoopMode( sourceClip.getDefaultLoopMode() );
        for ( const AnimationNotifyEvent& event : sourceClip.getNotifyTrack().getEvents() )
        {
            outClip.addNotify( event );
        }
        for ( const AnimationClipCurve& curve : sourceClip.getCurves() )
        {
            outClip.addCurve( curve );
        }
        // 루트 모션 트랙은 원본 루트를 가리켰으면 대상 루트로 옮긴다.
        const int32 sourceRootMotion        = sourceClip.getRootMotionTrack();
        const bool  bRootMotionOnSourceRoot = 0 <= sourceRootMotion && static_cast<size_t>( sourceRootMotion ) < listTrackToBone.size() &&
                                              listTrackToBone[static_cast<size_t>( sourceRootMotion )] == kRetargetBakeField<SourceRoot>.read( retargeter );
        if ( bRootMotionOnSourceRoot )
            outClip.setRootMotionTrack( static_cast<int32>( kRetargetBakeField<TargetRoot>.read( retargeter ) ) );
        return true;
    }

    bool RetargetClipBaker::bakeClipFile( const BakeStepKey<RetargetClipBaker>& /*key*/, const AssetID& profileID, const AssetID& sourceClipID, string_view outClipPath )
    {
        const string_view sourceClipPath = sourceClipID.view();
        const string_view profilePath    = profileID.view();
        // 입력은 디스크에서 사본으로 읽는다. 공유 캐시의 한 벌은 같은 임포트가 방금 다시 쓴 스켈레톤 · 클립보다 낡을 수 있고, 스탬프는 디스크 바이트를 섞는다.
        RetargetProfile profile;
        Skeleton        sourceSkeleton;
        Skeleton        targetSkeleton;
        AnimationClip   sourceClip;
        const bool      bLoaded = profile.loadCopyFromAsset( profileID ) && sourceSkeleton.loadCopyFromAsset( AssetID{ profile.getSourceSkeletonPath() } ) &&
                                  targetSkeleton.loadCopyFromAsset( AssetID{ profile.getTargetSkeletonPath() } ) && sourceClip.loadCopyFromAsset( sourceClipID );
        if ( bLoaded == false )
        {
            SW_LOG_ERROR_ID( "RetargetClipBaker.InputNotLoaded", "Retarget bake: '%#' / '%#' could not be loaded", profilePath, sourceClipPath );
            return false;
        }
        const IAnimationCodec*       pCodec = AnimationCodecRegistry::findCodec( sourceClip.getCodecID() );
        PoseRetargeter               retargeter;
        AnimationClip                baked;
        const bool                   bBaked   = pCodec != nullptr && retargeter.initialize( profile, sourceSkeleton, targetSkeleton, nullptr ) &&
                                                bakeClip( retargeter, sourceClip, sourceSkeleton, targetSkeleton, *pCodec, baked );
        const optional<AbsolutePath> clipFile = AbsolutePath::tryMake( outClipPath );
        const bool                   bCanSave = clipFile.has_value() && bBaked;
        if ( bCanSave == false || baked.saveToFile( *clipFile ) == false )
        {
            SW_LOG_ERROR_ID( "RetargetClipBaker.ClipNotBaked", "Retarget bake: '%#' could not be baked to '%#'", sourceClipPath, outClipPath );
            return false;
        }
        SW_LOG_INFO_ID( "RetargetClipBaker.ClipBaked", "Retarget bake: '%#' -> '%#' (%# tracks, %# s)", sourceClipPath, outClipPath, baked.getTrackCount(), baked.getDuration().toSeconds() );
        return true;
    }
} // namespace sw
