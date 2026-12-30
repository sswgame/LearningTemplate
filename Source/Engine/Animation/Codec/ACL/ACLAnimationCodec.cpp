#include "pch.h"

#include "Engine/Animation/Codec/ACL/ACLAnimationCodec.h"

#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"

#include <acl/compression/compress.h>
#include <acl/compression/track_array.h>
#include <acl/core/iallocator.h>
#include <acl/decompression/decompress.h>

namespace sw
{
    namespace
    {
        constexpr uint32 kCompressedBytesAlignmentMask = 15u; ///< ACL 압축 바이트는 16 바이트 정렬이다

        /**
         * @class ACLAllocator
         * @brief ACL 의 할당을 sw 할당자로 돌립니다(메모리 태그와 누수 검사에 나타납니다).
         */
        class ACLAllocator final : public acl::iallocator
        {
        public:
            void* allocate( size_t size, size_t alignment ) override { return Memory::allocateAligned( size, alignment ); }
            void  deallocate( void* pPointer, size_t /*size*/ ) override
            {
                if ( pPointer != nullptr )
                    Memory::free( pPointer );
            }
        };

        /**
         * @struct ACLPoseWriter
         * @brief 압축 해제한 값을 포즈 배열에 바로 씁니다. 트랙 번호가 곧 포즈의 본 번호입니다.
         */
        struct ACLPoseWriter final : public acl::track_writer
        {

            float3*      _pTranslation;
            quaternion*  _pRotation;
            float3*      _pScale;
            const uint8* _pTrackMask;
            ACLPoseWriter( Pose& inoutPose, const uint8* pTrackMask )
                : _pTranslation{ inoutPose.getTranslationData() }
                , _pRotation{ inoutPose.getRotationData() }
                , _pScale{ inoutPose.getScaleData() }
                , _pTrackMask{ pTrackMask }
            {
            }

            // 본 LOD: 마스크가 0 인 트랙은 ACL 이 디코드하지 않는다(언리얼 본 LOD 와 같은 방식이다).
            bool skip_track_rotation( uint32_t trackIndex ) const { return _pTrackMask != nullptr && _pTrackMask[trackIndex] == 0; }
            bool skip_track_translation( uint32_t trackIndex ) const { return _pTrackMask != nullptr && _pTrackMask[trackIndex] == 0; }
            bool skip_track_scale( uint32_t trackIndex ) const { return _pTrackMask != nullptr && _pTrackMask[trackIndex] == 0; }

            void RTM_SIMD_CALL write_rotation( uint32_t trackIndex, rtm::quatf_arg0 rotation ) const
            {
                _pRotation[trackIndex] = quaternion{ rtm::quat_get_x( rotation ), rtm::quat_get_y( rotation ), rtm::quat_get_z( rotation ), rtm::quat_get_w( rotation ) };
            }

            void RTM_SIMD_CALL write_translation( uint32_t trackIndex, rtm::vector4f_arg0 translation ) const
            {
                _pTranslation[trackIndex] = float3{ rtm::vector_get_x( translation ), rtm::vector_get_y( translation ), rtm::vector_get_z( translation ) };
            }

            void RTM_SIMD_CALL write_scale( uint32_t trackIndex, rtm::vector4f_arg0 scale ) const
            {
                _pScale[trackIndex] = float3{ rtm::vector_get_x( scale ), rtm::vector_get_y( scale ), rtm::vector_get_z( scale ) };
            }
        };

        /**
         * @brief 블롭을 ACL 트랙으로 봅니다. 정렬 · 머리 크기 · 태그 · 버전 · 적힌 크기가 맞지 않으면 nullptr 입니다.
         * @details `make_compressed_tracks` 는 오류 칸을 넘겨야만 머리를 검사한다. 머리보다 짧은 블롭은 그 검사가 버퍼 밖을 읽으므로 크기를 먼저 본다.
         */
        const acl::compressed_tracks* findCompressedTracks( const uint8* pBytes, size_t byteCount )
        {
            constexpr size_t kHeaderSize             = sizeof( acl::acl_impl::raw_buffer_header ) + sizeof( acl::acl_impl::tracks_header );
            const bool       bInvalidCompressedBytes = pBytes == nullptr || byteCount < kHeaderSize || ( reinterpret_cast<uintptr_t>( pBytes ) & kCompressedBytesAlignmentMask ) != 0;
            if ( bInvalidCompressedBytes )
                return nullptr;
            acl::error_result             error;
            const acl::compressed_tracks* pTracks = acl::make_compressed_tracks( pBytes, &error );
            const bool                    bMade   = pTracks != nullptr && error.any() == false;
            if ( bMade == false || pTracks->get_size() != byteCount )
                return nullptr;
            return pTracks;
        }

        const ACLAnimationCodec             s_aclCodec; // 상태가 없다
        const IAnimationCodec::AutoRegister s_aclCodecAutoRegister{ &s_aclCodec };
    } // namespace

    bool ACLAnimationCodec::compress( const AnimationRawClip& rawClip, const AnimationCodecSettings& settings, vector<uint8>& outBytes ) const
    {
        outBytes.clear();
        const uint32 trackCount      = rawClip.getTrackCount();
        const bool   bInvalidRawClip = rawClip._sampleCount == 0 || trackCount == 0 || rawClip._listSample.size() != static_cast<size_t>( rawClip._sampleCount ) * trackCount;
        if ( bInvalidRawClip )
            return false;

        ACLAllocator          allocator;
        acl::track_array_vqvf listTrack( allocator, trackCount );
        for ( uint32 trackIndex = 0; trackIndex < trackCount; ++trackIndex )
        {
            acl::track_desc_transformf desc{};
            desc.output_index   = trackIndex;
            const int32 parent  = trackIndex < rawClip._listTrackParent.size() ? rawClip._listTrackParent[trackIndex] : constant::InvalidIndex::kInt32;
            desc.parent_index   = parent >= 0 ? static_cast<uint32_t>( parent ) : acl::k_invalid_track_index;
            desc.precision      = settings._precision;
            desc.shell_distance = settings._shellDistance;

            acl::track_vqvf track = acl::track_vqvf::make_reserve( desc, allocator, rawClip._sampleCount, rawClip._sampleRate );
            for ( uint32 sampleIndex = 0; sampleIndex < rawClip._sampleCount; ++sampleIndex )
            {
                const BoneTransform& transform = rawClip.getSample( sampleIndex, trackIndex );
                const rtm::quatf     rotation  = rtm::quat_normalize(
                    rtm::quat_set( transform._rotation._x, transform._rotation._y, transform._rotation._z, transform._rotation._w ) );
                const rtm::vector4f translation = rtm::vector_set( transform._translation._x, transform._translation._y, transform._translation._z );
                const rtm::vector4f scale       = rtm::vector_set( transform._scale._x, transform._scale._y, transform._scale._z );
                track[sampleIndex]              = rtm::vqv_set( rotation, translation, scale );
            }
            listTrack[trackIndex] = std::move( track );
        }

        acl::compression_settings compressionSettings = acl::get_default_compression_settings();
        // 런타임이 TRS(qvv)로 합성하므로 오차도 그 합성으로 잰다. 기본값 automatic 은 행렬 합성(vqmf)이다.
        compressionSettings.transform_runtime_type = acl::transform_runtime_type_t::vqvf;
        // 손실 키프레임 빼기(0 = 끔). 기본 설정의 strip_trivial 은 정밀도 안에서 되살아나는 키프레임만 빼고, 이 문턱은 그 위로 더 뺀다. 단위는 정밀도와 같다(미터).
        // 출처: ACL 2.2.0 `acl/compression/compression_settings.h` 의 `compression_keyframe_stripping_settings::threshold`
        //       — "Keyframes that yield an error below or equal to this threshold will be removed."
        compressionSettings.keyframe_stripping.threshold = settings._keyFrameStripThreshold;

        acl::output_stats       stats;
        acl::compressed_tracks* pCompressed = nullptr;
        const acl::error_result result      = acl::compress_track_list( allocator, listTrack, compressionSettings, pCompressed, stats );
        if ( result.any() || pCompressed == nullptr )
        {
            SW_LOG_ERROR_ID( "ACLAnimationCodec.ACLCompressionFailed", "ACL compression failed: %#", result.c_str() );
            return false;
        }
        const uint32 size  = pCompressed->get_size();
        const uint8* pData = reinterpret_cast<const uint8*>( pCompressed );
        outBytes.assign( pData, pData + size );
        allocator.deallocate( pCompressed, size );
        return true;
    }

    bool ACLAnimationCodec::readTrackCount( const uint8* pBytes, size_t byteCount, uint32& outTrackCount ) const
    {
        outTrackCount                         = 0;
        const acl::compressed_tracks* pTracks = findCompressedTracks( pBytes, byteCount );
        // 해시까지 본다(본문 전체를 한 번 읽는 비용이라 클립을 읽을 때 한 번만 한다). 변환 트랙이 아니면 아래 쓰개가 다른 꼴로 읽는다.
        const bool bTracksValid = pTracks != nullptr && pTracks->is_valid( true ).any() == false;
        if ( bTracksValid == false || pTracks->get_track_type() != acl::track_type8::vqvf )
            return false;
        outTrackCount = pTracks->get_num_tracks();
        return true;
    }

    bool ACLAnimationCodec::decompressPose( const uint8* pBytes, size_t byteCount, float32 time, Pose& outPose, const uint8* pTrackMask ) const
    {
        const acl::compressed_tracks* pTracks = findCompressedTracks( pBytes, byteCount );
        if ( pTracks == nullptr )
            return false;

        acl::decompression_context<acl::default_transform_decompression_settings> context;
        if ( context.initialize( *pTracks ) == false )
            return false;
        outPose.resize( pTracks->get_num_tracks() );
        // 마스크가 없으면 ACL 이 모든 트랙의 세 값을 쓰므로 단위로 채우지 않는다(원본 코덱과 같다). 마스크가 있으면 건너뛴 트랙이 단위로 남아야 한다.
        if ( pTrackMask != nullptr )
            outPose.setToIdentity();
        context.seek( time, acl::sample_rounding_policy::none );
        ACLPoseWriter writer{ outPose, pTrackMask };
        context.decompress_tracks( writer );
        return true;
    }
} // namespace sw
