#include "pch.h"

#include "Engine/Animation/AnimationClip.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/ReadResult.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Data/Content/AssetIO.h"

namespace sw
{
    namespace
    {
        struct AnimationClipInternal
        {
            /** @brief 플래그 비트입니다. 반복을 나타냅니다. */
            static constexpr uint32 kFlagLoop = 1u;
            /** @brief 문자열 하나의 길이 상한입니다. 깨진 파일이 거대한 할당을 일으키지 않게 합니다. */
            static constexpr uint32 kMaxStringLength = 4096;

            /** @brief 곡선 키 줄이기가 보는 구간입니다(양 끝 키 번호, 양 끝은 남는 키다). */
            struct KeySpan
            {
                size_t _first{ 0 };
                size_t _last{ 0 };
            };

            /** @brief 길이 붙은 이름을 읽습니다. 상한을 넘으면 실패로 표시합니다 — 깨진 파일의 긴 글을 이름 표에 넣지 않습니다. */
            static hashed_string readName( ByteReader& reader )
            {
                string_view text;
                text = reader.readStringView();
                if ( reader.hasFailed() )
                    return hashed_string{};
                if ( text.size() > kMaxStringLength )
                {
                    reader.markFailed();
                    return hashed_string{};
                }
                return hashed_string( string( text ) );
            }
        };
    } // namespace

    float32 AnimationClipCurve::evaluate( float32 time ) const
    {
        return _listKey.empty() ? 0.0f : MathUtil::lerpKeys( _listKey, time );
    }

    uint32 AnimationClipCurve::reduceKeys( float32 tolerance )
    {
        const size_t keyCount = _listKey.size();
        if ( keyCount < 3 )
            return 0;
        vector<uint8> listKept( keyCount, SW_FALSE );
        listKept.front() = SW_TRUE;
        listKept.back()  = SW_TRUE;
        vector<AnimationClipInternal::KeySpan> listSpan;
        listSpan.push_back( AnimationClipInternal::KeySpan{ 0, keyCount - 1 } );
        while ( listSpan.empty() == false )
        {
            const AnimationClipInternal::KeySpan span = listSpan.back();
            listSpan.pop_back();
            const AnimationClipCurveKey& first    = _listKey[span._first];
            const AnimationClipCurveKey& last     = _listKey[span._last];
            const float32                duration = last._time - first._time;
            size_t                       farthest = span._first;
            float32                      maxError = tolerance;
            for ( size_t keyIndex = span._first + 1; keyIndex < span._last; ++keyIndex )
            {
                // 길이가 0 인 구간(시각이 같은 키들)은 보간할 수 없다 — 안쪽 키를 모두 남긴다.
                if ( duration <= 0.0f )
                {
                    listKept[keyIndex] = SW_TRUE;
                    continue;
                }
                const AnimationClipCurveKey& key   = _listKey[keyIndex];
                const float32                error = MathUtil::abs( key._value - MathUtil::lerp( first._value, last._value, ( key._time - first._time ) / duration ) );
                if ( error > maxError )
                {
                    maxError = error;
                    farthest = keyIndex;
                }
            }
            if ( farthest == span._first )
                continue; // 안쪽 키가 모두 허용 오차 안이다 — 양 끝만 남는다
            listKept[farthest] = SW_TRUE;
            listSpan.push_back( AnimationClipInternal::KeySpan{ span._first, farthest } );
            listSpan.push_back( AnimationClipInternal::KeySpan{ farthest, span._last } );
        }

        size_t keptCount = 0;
        for ( size_t keyIndex = 0; keyIndex < keyCount; ++keyIndex )
        {
            if ( listKept[keyIndex] == SW_FALSE )
                continue;
            _listKey[keptCount] = _listKey[keyIndex];
            ++keptCount;
        }
        _listKey.resize( keptCount );
        return static_cast<uint32>( keyCount - keptCount );
    }

    AnimationClip::AnimationClip()
        : _name{}
        , _listTrackName{}
        , _listCodecBlock{}
        , _codecByteCount{ 0 }
        , _notifyTrack{}
        , _listCurve{}
        , _duration{}
        , _rootMotionTrack{ constant::invalid_index::kInt32 }
        , _rootMotionStart{}
        , _rootMotionEnd{}
        , _codecID{ AnimationCodecID::Raw }
        , _loopMode{ LoopMode::Loop }
    {
    }

    const AnimationClipCurve* AnimationClip::findCurve( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&AnimationClipCurve::_name>( _listCurve, name );
    }

    bool AnimationClip::compressFrom( const AnimationRawClip& rawClip, const IAnimationCodec& codec, const AnimationCodecSettings& settings, AnimationCodecStats* pOutStats )
    {
        vector<uint8>       bytes;
        AnimationCodecStats stats{};
        if ( AnimationCodecRegistry::compressAndMeasure( codec, rawClip, settings, bytes, stats ) == false )
            return false;
        _listTrackName = rawClip._listTrackName;
        _duration      = rawClip.getDuration();
        _codecID       = codec.getID();
        assignCodecBytes( bytes.data(), bytes.size() );
        refreshRootMotionEnds();
        if ( pOutStats != nullptr )
            *pOutStats = stats;
        return true;
    }

    bool AnimationClip::trySampleTracks( float32 time, Pose& outTrackPose, const uint8* pTrackMask ) const
    {
        const IAnimationCodec* pCodec = AnimationCodecRegistry::findCodec( _codecID );
        if ( pCodec == nullptr || _codecByteCount == 0 )
            return false;
        return pCodec->decompressPose( getCodecData(), _codecByteCount, MathUtil::clamp( time, 0.0f, getPlayLength() ), outTrackPose, pTrackMask );
    }

    bool AnimationClip::tryMakeTrackToBoneMap( const Skeleton& skeleton, vector<optional<uint32>>& outListBone ) const
    {
        outListBone.resize( _listTrackName.size() );
        uint32               missingCount  = 0;
        const hashed_string* pFirstMissing = nullptr;
        for ( size_t trackIndex = 0; trackIndex < _listTrackName.size(); ++trackIndex )
        {
            // 비어 있으면 이 스켈레톤에 없는 트랙이다(아래에서 알린다).
            const optional<uint32> boneIndex = skeleton.findBoneIndex( _listTrackName[trackIndex] );
            outListBone[trackIndex]          = boneIndex;
            if ( boneIndex.has_value() )
                continue;
            ++missingCount;
            pFirstMissing = pFirstMissing != nullptr ? pFirstMissing : &_listTrackName[trackIndex];
        }
        if ( missingCount == 0 || skeleton.isPartial() )
            return true;
        SW_LOG_ERROR_ID( "AnimationClip.TracksNotInSkeleton", "Clip '%#': %# of %# tracks name bones the skeleton does not have (first: '%#') - wrong skeleton for this clip, or declare the skeleton a partial one", getName().c_str(), missingCount,
                         static_cast<uint32>( _listTrackName.size() ), pFirstMissing->c_str() );
        return false;
    }

    bool AnimationClip::samplePose( const Skeleton& skeleton, float32 time, const vector<optional<uint32>>& listTrackToBone, Pose& inoutPose, Pose& scratchTrackPose, bool bAnchorRootMotion,
                                    const uint8* pTrackMask ) const
    {
        if ( trySampleTracks( time, scratchTrackPose, pTrackMask ) == false )
            return false;
        copyTracksToPose( skeleton, scratchTrackPose, listTrackToBone, inoutPose, pTrackMask );
        // 루트 모션을 추출하면 그 본은 클립 시작 위치에 고정한다. 움직임은 오브젝트가 맡는다.
        const int32 rootTrack              = _rootMotionTrack;
        const bool  bRootMotionNotAnchored = bAnchorRootMotion == false || rootTrack < 0 || static_cast<size_t>( rootTrack ) >= listTrackToBone.size() || listTrackToBone[static_cast<size_t>( rootTrack )].has_value() == false;
        if ( bRootMotionNotAnchored )
            return true;
        if ( pTrackMask != nullptr && pTrackMask[rootTrack] == 0 )
            return true;
        const uint32        rootBone = *listTrackToBone[static_cast<size_t>( rootTrack )];
        BoneTransform       anchored = inoutPose.getBoneTransform( rootBone );
        const BoneTransform anchor   = skeleton.applyClipRule( rootBone, _rootMotionStart ); // 루트 모션 트랙의 시각 0 변환에 루트를 고정한다
        anchored._translation        = anchor._translation;
        anchored._rotation           = anchor._rotation;
        inoutPose.setBoneTransform( rootBone, anchored );
        return true;
    }

    void AnimationClip::copyTracksToPose( const Skeleton& skeleton, const Pose& trackPose, const vector<optional<uint32>>& listTrackToBone, Pose& inoutPose, const uint8* pTrackMask )
    {
        const uint32 trackCount = MathUtil::min( trackPose.getBoneCount(), static_cast<uint32>( listTrackToBone.size() ) );
        const bool   bClipRules = skeleton.hasClipRules(); // 대부분의 스켈레톤은 규칙이 없다 — 트랙마다 규칙 표를 보지 않는다
        // 트랙마다 `vector` 를 다시 읽지 않는다(검사 빌드의 접근마다 원자 연산, `Pose.cpp` 머리 주석).
        const optional<uint32>* const pTrackBone        = listTrackToBone.data();
        const float3* const           pTrackTranslation = trackPose.getTranslations().data();
        const quaternion* const       pTrackRotation    = trackPose.getRotations().data();
        const float3* const           pTrackScale       = trackPose.getScales().data();
        const uint32                  boneCount         = inoutPose.getBoneCount();
        float3* const                 pTranslation      = inoutPose.getTranslationData();
        quaternion* const             pRotation         = inoutPose.getRotationData();
        float3* const                 pScale            = inoutPose.getScaleData();
        for ( uint32 trackIndex = 0; trackIndex < trackCount; ++trackIndex )
        {
            const optional<uint32>& boneIndex      = pTrackBone[trackIndex];
            const bool              bTrackDisabled = pTrackMask != nullptr && pTrackMask[trackIndex] == 0;
            const bool              bSkipped       = boneIndex.has_value() == false || bTrackDisabled;
            if ( bSkipped || *boneIndex >= boneCount )
                continue;
            BoneTransform sampled{};
            sampled._translation = pTrackTranslation[trackIndex];
            sampled._rotation    = pTrackRotation[trackIndex];
            sampled._scale       = pTrackScale[trackIndex];
            if ( bClipRules )
                sampled = skeleton.applyClipRule( *boneIndex, sampled );
            pTranslation[*boneIndex] = sampled._translation;
            pRotation[*boneIndex]    = sampled._rotation;
            pScale[*boneIndex]       = sampled._scale;
        }
    }

    BoneTransform AnimationClip::sampleRootMotionTrack( float32 time, Pose& scratchTrackPose ) const
    {
        const bool bTrackInRange = 0 <= _rootMotionTrack && static_cast<size_t>( _rootMotionTrack ) < _listTrackName.size();
        if ( bTrackInRange == false || trySampleTracks( time, scratchTrackPose ) == false )
            return BoneTransform{};
        return scratchTrackPose.getBoneTransform( static_cast<uint32>( _rootMotionTrack ) );
    }

    void AnimationClip::refreshRootMotionEnds()
    {
        Pose scratch;
        _rootMotionStart = sampleRootMotionTrack( 0.0f, scratch );
        _rootMotionEnd   = sampleRootMotionTrack( getPlayLength(), scratch );
    }

    void AnimationClip::setRootMotionTrack( int32 trackIndex )
    {
        _rootMotionTrack = trackIndex;
        refreshRootMotionEnds();
    }

    BoneTransform AnimationClip::computeRootMotionDelta( const AnimationTimeStep& step ) const
    {
        BoneTransform delta{};
        if ( _rootMotionTrack < 0 )
            return delta;

        Pose                scratchTrackPose; // 두 번의 샘플이 한 버퍼를 쓴다
        const BoneTransform previous = sampleRootMotionTrack( step._previousTime, scratchTrackPose );
        const BoneTransform current  = sampleRootMotionTrack( step._currentTime, scratchTrackPose );
        if ( step._wrapCount == 0 )
        {
            delta._translation = current._translation - previous._translation;
            delta._rotation    = ( previous._rotation.inverse() * current._rotation ).normalized();
            return delta;
        }

        // 반복 경계를 넘었다. 끝까지 간 구간, 온 바퀴들, 처음부터 현재까지를 이어서 합친다.
        const BoneTransform& start    = _rootMotionStart;
        const BoneTransform& end      = _rootMotionEnd;
        const float3         loopMove = end._translation - start._translation;
        const quaternion     loopTurn = ( start._rotation.inverse() * end._rotation ).normalized();
        delta._translation            = ( end._translation - previous._translation ) + ( current._translation - start._translation );
        quaternion rotation           = ( previous._rotation.inverse() * end._rotation ).normalized();
        for ( uint32 loopIndex = 1; loopIndex < step._wrapCount; ++loopIndex )
        {
            delta._translation = delta._translation + loopMove;
            rotation           = ( rotation * loopTurn ).normalized();
        }
        delta._rotation = ( rotation * ( start._rotation.inverse() * current._rotation ) ).normalized();
        return delta;
    }

    void AnimationClip::assignCodecBytes( const uint8* pData, size_t byteCount )
    {
        AnimationCodecBlock::copyAligned( pData, byteCount, _listCodecBlock );
        _codecByteCount = byteCount;
    }

    void AnimationClip::makeBytes( vector<uint8>& outBytes ) const
    {
        outBytes.clear();
        ByteWriter writer{ outBytes };
        kFormat.write( outBytes );
        writer.writeUint32( _loopMode == LoopMode::Loop ? AnimationClipInternal::kFlagLoop : 0u );
        writer.writeFloat32( _duration.toSecondsFloat32() ); // 파일은 float 초다
        writer.writeString( _name.c_str() );
        writer.writeUint32( static_cast<uint32>( _listTrackName.size() ) );
        for ( const hashed_string& trackName : _listTrackName )
        {
            writer.writeString( trackName.c_str() );
        }
        writer.writeUint32( static_cast<uint32>( _rootMotionTrack ) );
        writer.writeUint32( static_cast<uint32>( _codecID ) );
        writer.writeUint32( static_cast<uint32>( _codecByteCount ) );
        writer.writeBytes( getCodecData(), _codecByteCount );
        writer.writeUint32( static_cast<uint32>( _notifyTrack.getEvents().size() ) );
        for ( const AnimationNotifyEvent& event : _notifyTrack.getEvents() )
        {
            writer.writeString( event._name.c_str() );
            writer.writeFloat32( event._time );
            writer.writeFloat32( event._duration.toSecondsFloat32() ); // 바이트 꼴은 float 초 그대로다(쿡 판을 올리지 않는다)
        }
        writer.writeUint32( static_cast<uint32>( _listCurve.size() ) );
        for ( const AnimationClipCurve& curve : _listCurve )
        {
            writer.writeString( curve._name.c_str() );
            writer.writeUint32( static_cast<uint32>( curve._listKey.size() ) );
            for ( const AnimationClipCurveKey& key : curve._listKey )
            {
                writer.writeFloat32( key._time );
                writer.writeFloat32( key._value );
            }
        }
    }

    bool AnimationClip::readFromBytes( const uint8* pData, size_t byteCount, string_view sourceLabel )
    {
        return StagedRead::into( *this, [&]( AnimationClip& staged )
        {
            ByteReader reader{ pData, pData != nullptr ? byteCount : 0 };
            if ( kFormat.read( reader, sourceLabel ) == false )
                return false;
            const uint32 flags            = reader.readUint32();
            staged._loopMode              = ( flags & AnimationClipInternal::kFlagLoop ) != 0 ? LoopMode::Loop : LoopMode::Once;
            const float32 durationSeconds = reader.readFloat32();
            staged._name                  = AnimationClipInternal::readName( reader );
            // 실패는 끈적하다 — 아래 끝의 `isFullyRead` 가 한 번에 본다.
            (void)reader.readCountedList( staged._listTrackName, sizeof( uint32 ), [&]( hashed_string& trackName )
            {
                trackName = AnimationClipInternal::readName( reader );
            } );
            staged._rootMotionTrack    = static_cast<int32>( reader.readUint32() );
            const uint32 codecValue    = reader.readUint32();
            const uint32 codecByteSize = reader.readUint32();
            const uint8* pCodecBytes   = nullptr;
            pCodecBytes                = reader.readView( codecByteSize );
            if ( reader.hasFailed() == false )
                staged.assignCodecBytes( pCodecBytes, codecByteSize );
            const uint32 notifyCount        = reader.readUint32();
            bool         bValidNotifyLength = true;
            if ( reader.validateElementCount( notifyCount, sizeof( uint32 ) * 3 ) )
            {
                for ( uint32 notifyIndex = 0; notifyIndex < notifyCount && reader.hasFailed() == false; ++notifyIndex )
                {
                    AnimationNotifyEvent event{};
                    event._name                 = AnimationClipInternal::readName( reader );
                    event._time                 = reader.readFloat32();
                    const float32 lengthSeconds = reader.readFloat32();
                    bValidNotifyLength          = bValidNotifyLength && lengthSeconds >= 0.0f &&
                                                  Duration::fromKeyUnit( lengthSeconds, constant::time::kNanosecondsPerSecond, event._duration );
                    staged._notifyTrack.addEvent( event );
                }
            }
            // 트랙 이름과 같다 — 실패는 아래 끝의 `isFullyRead` 가 본다.
            (void)reader.readCountedList( staged._listCurve, sizeof( uint32 ) * 2, [&]( AnimationClipCurve& curve ) -> bool
            {
                curve._name = AnimationClipInternal::readName( reader );
                return reader.readCountedList( curve._listKey, sizeof( float32 ) * 2, [&]( AnimationClipCurveKey& key )
                {
                    key._time  = reader.readFloat32();
                    key._value = reader.readFloat32();
                } );
            } );

            const bool             bCodecKnown = codecValue < static_cast<uint32>( AnimationCodecID::Count );
            const IAnimationCodec* pCodec      = bCodecKnown ? AnimationCodecRegistry::findCodec( static_cast<AnimationCodecID>( codecValue ) ) : nullptr;
            // 본 LOD 마스크는 트랙 이름 수 길이이고 코덱은 블롭의 트랙 수만큼 읽는다. 다른 파일에서 온 블롭(모드 팩)이면 마스크 밖을 읽으므로 여기서 맞춘다.
            uint32     codecTrackCount = 0;
            const bool bTracksMatch    = pCodec != nullptr && pCodec->readTrackCount( staged.getCodecData(), staged._codecByteCount, codecTrackCount ) &&
                                         codecTrackCount == staged._listTrackName.size();
            const bool bRootInRange    = constant::invalid_index::kInt32 <= staged._rootMotionTrack && staged._rootMotionTrack < static_cast<int32>( staged._listTrackName.size() );
            const bool bValidHeader    = durationSeconds >= 0.0f && Duration::fromKeyUnit( durationSeconds, constant::time::kNanosecondsPerSecond, staged._duration );
            // 커브 평가(`AnimationClipCurve::evaluate`)는 키 시각이 오름차순이라고 믿는다. NaN 도 여기서 진다.
            bool bCurveTimesSorted = true;
            for ( const AnimationClipCurve& curve : staged._listCurve )
            {
                for ( size_t keyIndex = 1; keyIndex < curve._listKey.size(); ++keyIndex )
                {
                    bCurveTimesSorted = bCurveTimesSorted && curve._listKey[keyIndex - 1]._time <= curve._listKey[keyIndex]._time;
                }
            }
            const bool bBadHeader     = bTracksMatch == false || bRootInRange == false || bValidHeader == false;
            const bool bBadBody       = bValidNotifyLength == false || bCurveTimesSorted == false;
            const bool bMalformedClip = reader.isFullyRead() == false || bBadHeader || bBadBody;
            if ( bMalformedClip )
            {
                SW_LOG_ERROR_ID( "AnimationClip.AnimationClipMalformed", "Animation clip '%#' is malformed", sourceLabel );
                return false;
            }
            staged._codecID = static_cast<AnimationCodecID>( codecValue );
            staged.refreshRootMotionEnds();
            return true;
        } );
    }

    bool AnimationClip::saveToFile( const AbsolutePath& absPath ) const
    {
        vector<uint8> bytes;
        makeBytes( bytes );
        return FileUtil::writeFile( absPath, bytes ).has_value();
    }

    bool AnimationClip::loadFromAsset( const AssetID& assetID )
    {
        return AssetIO::readWholeBinaryAsset( assetID, "애니메이션 클립", [this, &assetID]( const vector<uint8>& bytes )
        { return readFromBytes( bytes.data(), bytes.size(), assetID.view() ); } );
    }

    SW_SHARED_ASSET_CACHE( AnimationClip, AnimationClip, AnimationClip::kAssetType.withLoader( AssetTypeLoader::of<AnimationClip>( MemoryTag::Animation ) ) );
} // namespace sw
