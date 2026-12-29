#include "pch.h"

#include "Engine/Animation/Codec/IAnimationCodec.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Animation/Codec/ACL/ACLAnimationCodec.h"
#include "Engine/Animation/Codec/RawAnimationCodec.h"

namespace sw
{
    namespace
    {
        struct IAnimationCodecInternal
        {
            /** @brief 가상 정점 넷입니다. 본 원점과 세 축 방향(shell 거리를 곱한 위치)입니다. */
            static constexpr uint32 kVirtualVertexCount = 4;

            /** @brief 등록된 코덱 표입니다. 번호 순서입니다. */
            static const EnumArray<AnimationCodecID, const IAnimationCodec*>& getCodecTable()
            {
                // 코덱은 상태가 없다 — 표가 인스턴스를 든다(코덱마다 정적 접근자를 두지 않는다).
                static const RawAnimationCodec s_rawCodec;
                static const ACLAnimationCodec s_aclCodec;
                static const auto              s_arrCodec = EnumArray<AnimationCodecID, const IAnimationCodec*>::makeKeyed( {
                    {AnimationCodecID::Raw, &s_rawCodec},
                    {AnimationCodecID::ACL, &s_aclCodec},
                } );
                return s_arrCodec;
            }

            /** @brief 모델 공간 행렬로 가상 정점 하나를 옮깁니다. */
            static float3 transformVirtualVertex( const float4x4& model, uint32 vertexIndex, float32 shellDistance )
            {
                const float3 arrOffset[kVirtualVertexCount] = {
                    float3{},
                    float3{ shellDistance, 0.0f, 0.0f },
                    float3{ 0.0f, shellDistance, 0.0f },
                    float3{ 0.0f, 0.0f, shellDistance }
                };
                return float3::transform( arrOffset[vertexIndex], model );
            }

            /**
             * @brief 원본과 블롭을 같은 시각들(샘플마다, 그리고 샘플 사이 가운데)에서 샘플해, 모델 공간 가상 정점(본 원점과 세 축 방향 shell 거리)의 최대 거리를 측정합니다.
             * @details 코덱과 무관한 하나의 기준이라 Raw 와 ACL 을 같은 측정값으로 비교한다.
             */
            static float32 measureMaxError( const IAnimationCodec& codec, const AnimationRawClip& rawClip, const uint8* pBytes, size_t byteCount, float32 shellDistance )
            {
                if ( rawClip._sampleCount == 0 || rawClip.getTrackCount() == 0 )
                    return 0.0f;

                // 블롭은 16 바이트 정렬이어야 한다. 정렬된 사본에서 측정한다.
                vector<AnimationCodecBlock> listBlock;
                AnimationCodecBlock::copyAligned( pBytes, byteCount, listBlock );
                const uint8* pAligned = reinterpret_cast<const uint8*>( listBlock.data() );

                Pose             rawPose;
                Pose             codecPose;
                vector<float4x4> listRawModel;
                vector<float4x4> listCodecModel;
                float32          maxError   = 0.0f;
                const uint32     probeCount = rawClip._sampleCount > 1 ? ( rawClip._sampleCount - 1 ) * 2 + 1 : 1;
                const float32    probeSpan  = 0.5f / MathUtil::max( rawClip._sampleRate, 1.0f );
                for ( uint32 probeIndex = 0; probeIndex < probeCount; ++probeIndex )
                {
                    const float32 time = MathUtil::min( static_cast<float32>( probeIndex ) * probeSpan, rawClip.getDuration().toSecondsFloat32() );
                    rawClip.sample( time, rawPose );
                    if ( codec.decompressPose( pAligned, byteCount, time, codecPose, nullptr ) == false )
                        return MathUtil::kMaxFloat;
                    rawPose.computeModelSpace( rawClip._listTrackParent, listRawModel );
                    codecPose.computeModelSpace( rawClip._listTrackParent, listCodecModel );
                    for ( size_t trackIndex = 0; trackIndex < listRawModel.size() && trackIndex < listCodecModel.size(); ++trackIndex )
                    {
                        for ( uint32 vertexIndex = 0; vertexIndex < IAnimationCodecInternal::kVirtualVertexCount; ++vertexIndex )
                        {
                            const float3 rawVertex   = IAnimationCodecInternal::transformVirtualVertex( listRawModel[trackIndex], vertexIndex, shellDistance );
                            const float3 codecVertex = IAnimationCodecInternal::transformVirtualVertex( listCodecModel[trackIndex], vertexIndex, shellDistance );
                            maxError                 = MathUtil::max( maxError, float3::getDistance( rawVertex, codecVertex ) );
                        }
                    }
                }
                return maxError;
            }
        };
    } // namespace

    void AnimationRawClip::sample( float32 time, Pose& outPose ) const
    {
        const uint32 trackCount = getTrackCount();
        outPose.resize( trackCount );
        if ( _sampleCount == 0 || trackCount == 0 )
            return;

        uint32  firstSample  = 0;
        uint32  secondSample = 0;
        float32 alpha        = 0.0f;
        computeSamplePair( time, _sampleRate, _sampleCount, firstSample, secondSample, alpha );
        for ( uint32 trackIndex = 0; trackIndex < trackCount; ++trackIndex )
        {
            outPose.setBoneTransform( trackIndex, BoneTransform::blend( getSample( firstSample, trackIndex ), getSample( secondSample, trackIndex ), alpha ) );
        }
    }

    void AnimationRawClip::computeSamplePair( float32 time, float32 sampleRate, uint32 sampleCount, uint32& outFirst, uint32& outSecond, float32& outAlpha )
    {
        const float32 frame = MathUtil::clamp( time * sampleRate, 0.0f, static_cast<float32>( sampleCount - 1 ) );
        outFirst            = static_cast<uint32>( frame );
        outSecond           = MathUtil::min( outFirst + 1, sampleCount - 1 );
        outAlpha            = frame - static_cast<float32>( outFirst );
    }

    void AnimationCodecBlock::copyAligned( const uint8* pData, size_t byteCount, vector<AnimationCodecBlock>& outListBlock )
    {
        outListBlock.clear(); // 마지막 블록의 남는 바이트를 0 으로 둔다
        outListBlock.resize( ( byteCount + sizeof( AnimationCodecBlock ) - 1 ) / sizeof( AnimationCodecBlock ) );
        if ( byteCount > 0 )
            Memory::copy( outListBlock.data(), pData, byteCount );
    }

    const IAnimationCodec* AnimationCodecRegistry::findCodec( AnimationCodecID id )
    {
        return id < AnimationCodecID::Count ? IAnimationCodecInternal::getCodecTable()[id] : nullptr;
    }

    const IAnimationCodec* AnimationCodecRegistry::findCodecByName( string_view name )
    {
        for ( const IAnimationCodec* pCodec : IAnimationCodecInternal::getCodecTable() )
        {
            if ( StringUtil::equals( name, string_view( pCodec->getName() ), TextCase::IgnoreCase ) )
                return pCodec;
        }
        return nullptr;
    }

    bool AnimationCodecRegistry::compressAndMeasure( const IAnimationCodec& codec, const AnimationRawClip& rawClip, const AnimationCodecSettings& settings, vector<uint8>& outBytes,
                                                     AnimationCodecStats& outStats )
    {
        outStats = AnimationCodecStats{};
        if ( codec.compress( rawClip, settings, outBytes ) == false )
            return false;
        outStats._rawByteCount        = rawClip._sampleCount * rawClip.getTrackCount() * AnimationRawClip::kFloatPerSample * static_cast<uint32>( sizeof( float32 ) );
        outStats._compressedByteCount = static_cast<uint32>( outBytes.size() );
        outStats._maxError            = IAnimationCodecInternal::measureMaxError( codec, rawClip, outBytes.data(), outBytes.size(), settings._shellDistance );
        return true;
    }
} // namespace sw
