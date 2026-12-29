#include "pch.h"

#include "Engine/Animation/Retarget/PoseRetargeter.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_set.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Codec/IAnimationCodec.h"
#include "Engine/Animation/Skeletal/Skeleton.h"

namespace sw
{
    namespace
    {
        struct PoseRetargeterInternal
        {
            static constexpr float32 kUsableReachRatio = 0.999f; ///< 다 편 팔은 꺾는 방향을 잃는다

            /** @brief 파일 베이크의 샘플율(Hz)입니다. 임포트 규칙의 기본과 같습니다. */
            static constexpr float32 kBakeSampleRate = 30.0f;

            [[nodiscard]] static bool tryGetBone( const Skeleton& skeleton, const hashed_string& name, const utf8* pSide, uint32& outBone )
            {
                const optional<uint32> boneIndex = skeleton.findBoneIndex( name );
                if ( boneIndex.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "PoseRetargeter.RetargetSkeletonNoBone", "Retarget: %# skeleton has no bone '%#'", pSide, name.c_str() );
                    return false;
                }
                outBone = *boneIndex;
                return true;
            }
        };
    } // namespace

    PoseRetargeter::PoseRetargeter()
        : _listPair{}
        , _listIKChain{}
        , _listGoal{}
        , _listSourceParent{}
        , _listTargetParent{}
        , _targetReference{}
        , _sourceBuffer{}
        , _targetBuffer{}
        , _sourceRootReference{}
        , _targetRootReference{}
        , _sourcePelvisReference{}
        , _targetPelvisReference{}
        , _heightRatio{ 1.0f }
        , _sourceRoot{ 0 }
        , _targetRoot{ 0 }
        , _sourcePelvis{ 0 }
        , _targetPelvis{ 0 }
        , _translationMode{ RetargetTranslationMode::ScaleByPelvisHeight }
        , _bInitialized{ SW_FALSE }
    {
    }

    bool PoseRetargeter::initialize( const RetargetProfile& profile, const Skeleton& sourceSkeleton, const Skeleton& targetSkeleton, const Pose* pTargetReference )
    {
        _bInitialized = SW_FALSE;
        _listPair.clear();
        _listIKChain.clear();
        _listSourceParent = sourceSkeleton.getParentIndices();
        _listTargetParent = targetSkeleton.getParentIndices();
        if ( pTargetReference != nullptr && pTargetReference->getBoneCount() == targetSkeleton.getBoneCount() )
            _targetReference = *pTargetReference;
        else
            _targetReference.setToReference( targetSkeleton );
        // 리타깃 포즈는 넘겨받은 덮어쓰기(본 비율) 위에 얹는다 — 회전 차이의 기준이 되는 대상 레퍼런스가 이 포즈다.
        if ( PoseRetargeter::applyTargetPose( profile, targetSkeleton, _targetReference ) == false )
            return false;
        _translationMode = profile.getTranslationMode();

        const bool bOk = PoseRetargeterInternal::tryGetBone( sourceSkeleton, profile.getSourceRoot(), "source", _sourceRoot ) &&
                         PoseRetargeterInternal::tryGetBone( targetSkeleton, profile.getTargetRoot(), "target", _targetRoot ) &&
                         PoseRetargeterInternal::tryGetBone( sourceSkeleton, profile.getSourcePelvis(), "source", _sourcePelvis ) &&
                         PoseRetargeterInternal::tryGetBone( targetSkeleton, profile.getTargetPelvis(), "target", _targetPelvis );
        if ( bOk == false )
            return false;

        Pose sourceReference;
        sourceReference.setToReference( sourceSkeleton );
        _sourceBuffer.initialize( sourceReference, _listSourceParent );
        _targetBuffer.initialize( _targetReference, _listTargetParent );

        vector<uint32> listSourceBone;
        vector<uint32> listTargetBone;
        listSourceBone.push_back( _sourceRoot );
        listTargetBone.push_back( _targetRoot );
        listSourceBone.push_back( _sourcePelvis );
        listTargetBone.push_back( _targetPelvis );
        if ( collectChainBones( profile, sourceSkeleton, targetSkeleton, listSourceBone, listTargetBone ) == false )
            return false;
        if ( collectNamedBones( profile, sourceSkeleton, targetSkeleton, listSourceBone, listTargetBone ) == false )
            return false;
        populatePairs( listSourceBone, listTargetBone );

        _sourceRootReference       = _sourceBuffer.getModelPosition( _sourceRoot );
        _targetRootReference       = _targetBuffer.getModelPosition( _targetRoot );
        _sourcePelvisReference     = _sourceBuffer.getModelPosition( _sourcePelvis );
        _targetPelvisReference     = _targetBuffer.getModelPosition( _targetPelvis );
        const float32 sourceHeight = _sourcePelvisReference._y - _sourceRootReference._y;
        const float32 targetHeight = _targetPelvisReference._y - _targetRootReference._y;
        _heightRatio               = ( MathUtil::abs( sourceHeight ) > MathUtil::kEpsilon ) ? targetHeight / sourceHeight : 1.0f;
        if ( profile.getHeightRatioOverride() > 0.0f )
            _heightRatio = profile.getHeightRatioOverride();
        _bInitialized = SW_TRUE;
        return true;
    }

    bool PoseRetargeter::collectChainBones( const RetargetProfile& profile, const Skeleton& sourceSkeleton, const Skeleton& targetSkeleton, vector<uint32>& inoutListSourceBone,
                                            vector<uint32>& inoutListTargetBone )
    {
        bool bOk = true;
        for ( const RetargetChain& chain : profile.getChains() )
        {
            vector<uint32> listChainSource;
            vector<uint32> listChainTarget;
            for ( const hashed_string& name : chain._listSourceBone )
            {
                uint32 bone = 0;
                bOk         = bOk && PoseRetargeterInternal::tryGetBone( sourceSkeleton, name, "source", bone );
                listChainSource.push_back( bone );
            }
            for ( const hashed_string& name : chain._listTargetBone )
            {
                uint32 bone = 0;
                bOk         = bOk && PoseRetargeterInternal::tryGetBone( targetSkeleton, name, "target", bone );
                listChainTarget.push_back( bone );
            }
            const bool bInvalidBoneChains = bOk == false || listChainSource.empty() || listChainTarget.empty();
            if ( bInvalidBoneChains )
                return false;
            // 본마다 사슬을 따라 잰 길이 비율(첫 본 0 · 끝 본 1)이 가장 가까운 원본 본을 고른다 — 언리얼 IK Retargeter 의 FK 사슬 매개변수 짝짓기.
            // 본 순번 비율은 길이를 모른다: KayKit 팔(위팔 · 아래팔 · 손목 · 손) → UBC 팔(위팔 · 아래팔 · 손)에서 UBC 아래팔이 손목 본을 받았다(길이 비율 0.50 ↔ 손목 0.87, 아래팔 0.42).
            const vector<float32> listSourceParameter = makeChainParameters( _sourceBuffer, listChainSource );
            const vector<float32> listTargetParameter = makeChainParameters( _targetBuffer, listChainTarget );
            for ( size_t targetIndex = 0; targetIndex < listChainTarget.size(); ++targetIndex )
            {
                size_t sourceIndex = 0;
                for ( size_t candidate = 1; candidate < listChainSource.size(); ++candidate )
                {
                    const float32 distance = MathUtil::abs( listSourceParameter[candidate] - listTargetParameter[targetIndex] );
                    if ( distance < MathUtil::abs( listSourceParameter[sourceIndex] - listTargetParameter[targetIndex] ) )
                        sourceIndex = candidate;
                }
                inoutListSourceBone.push_back( listChainSource[sourceIndex] );
                inoutListTargetBone.push_back( listChainTarget[targetIndex] );
            }
            if ( chain._bIKGoal && listChainTarget.size() > RigIKSolver::kMaxChainBone )
            {
                SW_LOG_ERROR_ID( "PoseRetargeter.RetargetIKChainTooLong", "Retarget: IK goal chain '%#' has %# target bones, more than a FABRIK chain holds (%#)", chain._name.c_str(),
                                 listChainTarget.size(), RigIKSolver::kMaxChainBone );
                return false;
            }
            if ( chain._bIKGoal && listChainTarget.size() >= 2 )
            {
                IKChain ikChain{};
                ikChain._listTargetBone     = listChainTarget;
                ikChain._sourceEnd          = listChainSource.back();
                ikChain._sourceEndReference = _sourceBuffer.getModelPosition( listChainSource.back() );
                ikChain._targetEndReference = _targetBuffer.getModelPosition( listChainTarget.back() );
                _listIKChain.push_back( ikChain );
            }
        }
        return true;
    }

    vector<float32> PoseRetargeter::makeChainParameters( RigPoseBuffer& buffer, const vector<uint32>& listChainBone )
    {
        vector<float32> listParameter( listChainBone.size(), 0.0f );
        for ( size_t index = 1; index < listChainBone.size(); ++index )
        {
            listParameter[index] = listParameter[index - 1] + ( buffer.getModelPosition( listChainBone[index] ) - buffer.getModelPosition( listChainBone[index - 1] ) ).getLength();
        }
        const float32 length = listParameter.back();
        for ( float32& parameter : listParameter )
        {
            parameter = length > MathUtil::kEpsilon ? parameter / length : 0.0f; // 본 하나인 사슬은 길이가 없다 — 모두 0 이라 대상 본마다 그 본을 받는다
        }
        return listParameter;
    }

    bool PoseRetargeter::collectNamedBones( const RetargetProfile& profile, const Skeleton& sourceSkeleton, const Skeleton& targetSkeleton, vector<uint32>& inoutListSourceBone,
                                            vector<uint32>& inoutListTargetBone ) const
    {
        // 본 이름 테이블과 같은 이름 짝은 사슬 뒤에 넣는다. populatePairs 의 중복 검사가 먼저 정한 짝을 남긴다.
        for ( const RetargetBonePair& namePair : profile.getBonePairs() )
        {
            uint32     sourceBone = 0;
            uint32     targetBone = 0;
            const bool bOk        = PoseRetargeterInternal::tryGetBone( sourceSkeleton, namePair._source, "source", sourceBone ) &&
                                    PoseRetargeterInternal::tryGetBone( targetSkeleton, namePair._target, "target", targetBone );
            if ( bOk == false )
                return false;
            inoutListSourceBone.push_back( sourceBone );
            inoutListTargetBone.push_back( targetBone );
        }
        if ( profile.shouldMapSameNames() )
        {
            for ( uint32 targetBone = 0; targetBone < targetSkeleton.getBoneCount(); ++targetBone )
            {
                // 같은 이름 짝짓기다 — 원본에 없는 대상 본은 짝이 없는 것이 정상이다.
                const optional<uint32> sourceBone = sourceSkeleton.findBoneIndex( targetSkeleton.getBone( targetBone )._name );
                if ( sourceBone.has_value() == false )
                    continue;
                inoutListSourceBone.push_back( *sourceBone );
                inoutListTargetBone.push_back( targetBone );
            }
        }
        return true;
    }

    void PoseRetargeter::populatePairs( const vector<uint32>& listSourceBone, const vector<uint32>& listTargetBone )
    {
        unordered_set<uint32> uniqueTarget;
        uniqueTarget.reserve( listTargetBone.size() );
        for ( size_t index = 0; index < listTargetBone.size(); ++index )
        {
            if ( uniqueTarget.insert( listTargetBone[index] ).second == false )
                continue;
            BonePair pair{};
            pair._source                  = listSourceBone[index];
            pair._target                  = listTargetBone[index];
            pair._sourceReferenceRotation = _sourceBuffer.getModelRotation( pair._source );
            pair._targetReferenceRotation = _targetBuffer.getModelRotation( pair._target );
            _listPair.push_back( pair );
        }
        // 대상 본 순서(부모가 먼저)로 처리한다. 모델 회전을 쓸 때 부모가 이미 이번 값이어야 하기 때문이다.
        VectorUtil::sort( _listPair, Ascending<&BonePair::_target>{} );
    }

    bool PoseRetargeter::applyTargetPose( const RetargetProfile& profile, const Skeleton& targetSkeleton, Pose& inoutPose )
    {
        if ( inoutPose.getBoneCount() != targetSkeleton.getBoneCount() )
        {
            SW_LOG_ERROR_ID( "PoseRetargeter.RetargetTargetPoseBones", "Retarget: the target pose has %# bones but the target skeleton has %#", inoutPose.getBoneCount(), targetSkeleton.getBoneCount() );
            return false;
        }
        // 한 본이라도 없으면 아무것도 바꾸지 않는다(일부만 얹은 포즈로 몰래 이어 가지 않는다).
        vector<uint32> listBone;
        for ( const RetargetPoseBone& poseBone : profile.getTargetPose() )
        {
            uint32 bone = 0;
            if ( PoseRetargeterInternal::tryGetBone( targetSkeleton, poseBone._bone, "target", bone ) == false )
                return false;
            listBone.push_back( bone );
        }
        for ( size_t index = 0; index < listBone.size(); ++index )
        {
            BoneTransform local = inoutPose.getBoneTransform( listBone[index] );
            local._rotation     = ( quaternion::makeFromYawPitchRoll( profile.getTargetPose()[index]._rotation.radians() ) * local._rotation ).normalized();
            inoutPose.setBoneTransform( listBone[index], local );
        }
        return true;
    }

    void PoseRetargeter::retarget( const Pose& sourcePose, Pose& outTargetPose )
    {
        outTargetPose = _targetReference;
        if ( _bInitialized == SW_FALSE )
            return;
        // 묶은 원본 스켈레톤과 본 수가 다른 포즈(다른 스켈레톤의 클립 · 핫 리로드 뒤 남은 포즈)는 짝 번호가 그 포즈를 가리키지 않는다 — 레퍼런스를 내고 한 번 알린다.
        if ( sourcePose.getBoneCount() != _listSourceParent.size() )
        {
            SW_LOG_ERROR_ONCE_ID( "PoseRetargeter.RetargetSourcePoseBones", "Retarget: the source pose has %# bones but the bound source skeleton has %#", sourcePose.getBoneCount(),
                                  _listSourceParent.size() );
            return;
        }
        _sourceBuffer.initialize( sourcePose, _listSourceParent );
        _targetBuffer.initialize( _targetReference, _listTargetParent );

        // 1) 모델 공간 회전 차이를 옮긴다.
        for ( const BonePair& pair : _listPair )
        {
            const quaternion delta = ( _sourceBuffer.getModelRotation( pair._source ) * pair._sourceReferenceRotation.inverse() ).normalized();
            _targetBuffer.setModelRotation( pair._target, delta * pair._targetReferenceRotation );
        }

        // 2) 루트와 골반 이동: 레퍼런스에서 움직인 만큼을 높이 비로 옮긴다.
        if ( _translationMode != RetargetTranslationMode::None )
        {
            const float32 scale = ( _translationMode == RetargetTranslationMode::ScaleByPelvisHeight ) ? _heightRatio : 1.0f;
            _targetBuffer.setModelPosition( _targetRoot, _targetRootReference + ( _sourceBuffer.getModelPosition( _sourceRoot ) - _sourceRootReference ) * scale );
            _targetBuffer.setModelPosition( _targetPelvis, _targetPelvisReference + ( _sourceBuffer.getModelPosition( _sourcePelvis ) - _sourcePelvisReference ) * scale );
        }

        // 3) IK 목표: 원본 끝이 레퍼런스에서 움직인 만큼(높이 비)을 대상 끝 레퍼런스에 더한 위치다.
        const float32 goalScale = ( _translationMode == RetargetTranslationMode::Copy ) ? 1.0f : _heightRatio;
        _listGoal.resize( _listIKChain.size() );
        float32 pelvisDrop = 0.0f;
        for ( size_t chainIndex = 0; chainIndex < _listIKChain.size(); ++chainIndex )
        {
            const IKChain& chain  = _listIKChain[chainIndex];
            const float3   goal   = chain._targetEndReference + ( _sourceBuffer.getModelPosition( chain._sourceEnd ) - chain._sourceEndReference ) * goalScale;
            _listGoal[chainIndex] = goal;
            // 다리를 다 펴도 닿지 않는 목표(늘린 다리의 보폭 끝)면 골반을 그만큼 내려, 발이 목표에서 떨어지지 않게(미끄러지지 않게) 한다.
            float32 reach = 0.0f;
            for ( size_t boneIndex = 1; boneIndex < chain._listTargetBone.size(); ++boneIndex )
            {
                reach += ( _targetBuffer.getModelPosition( chain._listTargetBone[boneIndex] ) - _targetBuffer.getModelPosition( chain._listTargetBone[boneIndex - 1] ) ).getLength();
            }
            const float3  toGoal     = goal - _targetBuffer.getModelPosition( chain._listTargetBone.front() );
            const float32 usable     = reach * PoseRetargeterInternal::kUsableReachRatio;
            const float32 horizontal = toGoal._x * toGoal._x + toGoal._z * toGoal._z;
            if ( toGoal.getLength() <= usable || horizontal >= usable * usable )
                continue;
            pelvisDrop = MathUtil::min( pelvisDrop, toGoal._y + MathUtil::sqrt( usable * usable - horizontal ) );
        }
        if ( pelvisDrop < 0.0f )
            _targetBuffer.setModelPosition( _targetPelvis, _targetBuffer.getModelPosition( _targetPelvis ) + float3{ 0.0f, pelvisDrop, 0.0f } );

        // 끝 본의 모델 회전은 1 의 값을 지킨다.
        const RigSolveSpace        space{};
        RigIKSolver::ChainSettings settings{};
        for ( size_t chainIndex = 0; chainIndex < _listIKChain.size(); ++chainIndex )
        {
            const IKChain&   chain       = _listIKChain[chainIndex];
            const uint32     targetEnd   = chain._listTargetBone.back();
            const quaternion endRotation = _targetBuffer.getModelRotation( targetEnd );
            if ( chain._listTargetBone.size() == 3 )
                (void)RigIKSolver::solveTwoBone( _targetBuffer, chain._listTargetBone[0], chain._listTargetBone[1], targetEnd, _listGoal[chainIndex], nullptr, RigIKSolver::TwoBoneSettings{}, space );
            else
                (void)RigIKSolver::solveFABRIK( _targetBuffer, chain._listTargetBone, _listGoal[chainIndex], {}, settings, space );
            _targetBuffer.setModelRotation( targetEnd, endRotation );
        }

        _targetBuffer.writeTo( outTargetPose );
    }

    bool PoseRetargeter::bakeClip( const BakeStepKey<PoseRetargeter>& /*key*/, PoseRetargeter& retargeter, const AnimationClip& sourceClip, const Skeleton& sourceSkeleton,
                                   const Skeleton& targetSkeleton, float32 sampleRate, const IAnimationCodec& codec, const AnimationCodecSettings& settings, AnimationClip& outClip )
    {
        if ( retargeter.isInitialized() == false || sampleRate <= 0.0f )
            return false;
        const float32 duration    = sourceClip.getPlayLength();
        const uint32  sampleCount = MathUtil::max( 2u, MathUtil::roundToIntClamped<uint32>( MathUtil::ceil( duration * sampleRate ) ) + 1u );

        AnimationRawClip raw;
        raw._sampleCount = sampleCount;
        raw._sampleRate  = ( duration > 0.0f ) ? static_cast<float32>( sampleCount - 1 ) / duration : sampleRate;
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
                SW_LOG_ERROR_ID( "PoseRetargeter.RetargetBakeClipCould", "Retarget bake: clip '%#' could not be sampled", sourceClip.getName().c_str() );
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
        if ( outClip.compressFrom( raw, codec, settings, nullptr ) == false )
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
                                              listTrackToBone[static_cast<size_t>( sourceRootMotion )] == retargeter.getSourceRootBone();
        if ( bRootMotionOnSourceRoot )
            outClip.setRootMotionTrack( static_cast<int32>( retargeter.getTargetRootBone() ) );
        return true;
    }

    bool PoseRetargeter::bakeClipFile( const BakeStepKey<PoseRetargeter>& key, const AssetID& profileID, const AssetID& sourceClipID, string_view outClipPath )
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
            SW_LOG_ERROR_ID( "PoseRetargeter.RetargetBakeCouldNot", "Retarget bake: '%#' / '%#' could not be loaded", profilePath, sourceClipPath );
            return false;
        }
        const IAnimationCodec*       pCodec = AnimationCodecRegistry::findCodec( sourceClip.getCodecID() );
        PoseRetargeter               retargeter;
        AnimationClip                baked;
        const bool                   bBaked   = pCodec != nullptr && retargeter.initialize( profile, sourceSkeleton, targetSkeleton, nullptr ) &&
                                                bakeClip( key, retargeter, sourceClip, sourceSkeleton, targetSkeleton, PoseRetargeterInternal::kBakeSampleRate, *pCodec, AnimationCodecSettings{}, baked );
        const optional<AbsolutePath> clipFile = AbsolutePath::tryMake( outClipPath );
        const bool                   bCanSave = clipFile.has_value() && bBaked;
        if ( bCanSave == false || baked.saveToFile( *clipFile ) == false )
        {
            SW_LOG_ERROR_ID( "PoseRetargeter.RetargetBakeCouldNot2", "Retarget bake: '%#' could not be baked to '%#'", sourceClipPath, outClipPath );
            return false;
        }
        SW_LOG_INFO_ID( "PoseRetargeter.RetargetBakeTracks", "Retarget bake: '%#' -> '%#' (%# tracks, %# s)", sourceClipPath, outClipPath, baked.getTrackCount(), baked.getDuration().toSeconds() );
        return true;
    }

} // namespace sw
