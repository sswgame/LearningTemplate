#pragma once
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"

namespace sw::test
{
    /** @brief 받아들인 `updateBufferRegions` 의 바이트를 버퍼마다 목적 자리에 모아 두는 가짜 장치입니다(올린 내용과 양을 본다). */
    class ContentRecordingRHIDevice final : public FakeRHIDevice
    {
    public:
        unordered_map<RHIBufferHandle, vector<uint8>> _mapContent;
        unordered_map<RHIBufferHandle, uint64>        _mapUploadedBytes; ///< 버퍼마다 받아들인 바이트 합
        uint32 _busyUpdateIndex{ constant::invalid_index::kUint32 };     ///< 이 차례(0 부터)의 갱신 하나만 `Busy` 로 답한다
        uint32 _updateAttemptCount{ 0 };                                 ///< 받지 않은 것까지 센 갱신 수

        /** @brief 버퍼 @p buffer 에 올린 바이트의 끝(가장 먼 목적 끝)입니다. 올린 적이 없으면 0 입니다. */
        size_t getContentBytes( RHIBufferHandle buffer ) const
        {
            const auto it = _mapContent.find( buffer );
            return it != _mapContent.end() ? it->second.size() : 0u;
        }
        /** @brief 버퍼 @p buffer 에 받아들인 업로드 바이트의 합입니다. */
        uint64 getUploadedBytes( RHIBufferHandle buffer ) const
        {
            const auto it = _mapUploadedBytes.find( buffer );
            return it != _mapUploadedBytes.end() ? it->second : 0u;
        }
        /** @brief 버퍼 @p buffer 의 @p byteOffset 에서 @p T 하나를 읽습니다. 부르는 쪽이 `getContentBytes` 로 범위를 먼저 확인한다. */
        template <typename T>
        T read( RHIBufferHandle buffer, size_t byteOffset ) const
        {
            T value{};
            Memory::copy( &value, _mapContent.find( buffer )->second.data() + byteOffset, sizeof( T ) );
            return value;
        }

    protected: // 기반처럼 보호 구역이다
        RHISubmitResult updateBufferRegionsNative( const RHICheckedBufferRegions& regions ) override
        {
            if ( _updateAttemptCount++ == _busyUpdateIndex )
                return RHISubmitResult::Busy;
            const RHISubmitResult result = FakeRHIDevice::updateBufferRegionsNative( regions );
            if ( result != RHISubmitResult::Accepted )
                return result;
            vector<uint8>& listByte = _mapContent[regions.getBuffer()];
            for ( uint32 regionIndex = 0; regionIndex < regions.getRegionCount(); ++regionIndex )
            {
                const RHIBufferCopyRegion& region  = regions.getRegion( regionIndex );
                const size_t               endByte = static_cast<size_t>( region._destinationOffset ) + region._sizeBytes;
                if ( listByte.size() < endByte )
                    listByte.resize( endByte );
                Memory::copy( listByte.data() + region._destinationOffset, regions.getRegionSource( regionIndex ), region._sizeBytes );
            }
            _mapUploadedBytes[regions.getBuffer()] += regions.getTotalBytes();
            return result;
        }
    };
} // namespace sw::test
