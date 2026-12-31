#pragma once
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"

namespace sw::test
{
    /** @brief 받아들인 `updateBufferRegions` 와 정점 · 인덱스 버퍼 첫 내용의 바이트를 버퍼마다 목적 자리에 모아 두는 가짜 장치입니다(올린 내용과 양을 본다). */
    class ContentRecordingRHIDevice final : public FakeRHIDevice
    {
    public:
        unordered_map<RHIBufferHandle, vector<uint8>> _mapContent;
        unordered_map<RHIBufferHandle, uint64>        _mapUploadedBytes; ///< 버퍼마다 받아들인 바이트 합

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
        /** @brief 업로드 메모리를 매핑해 두는 백엔드가 큰 갱신을 내는 길(`fillFromRegions`)로 올립니다. 채우기가 기본 구현이라 내용은 `_mapContent` 에 남는다. */
        RHISubmitResult updateThroughFill( RHIBufferHandle buffer, const void* pSource, uint64 sourceBytes, const vector<RHIBufferCopyRegion>& listRegion )
        {
            return fillFromRegions( RHICheckedBufferRegions::check( buffer, findBufferAccessBytesNative( buffer ), pSource, sourceBytes, listRegion.data(), static_cast<uint32>( listRegion.size() ), "test" ) );
        }
        /** @brief @p list 에 기록된 버퍼 복사를 순서대로 내용에 적용합니다(GPU 가 그 리스트를 실행한 뒤의 내용). 원본에 올린 적이 없는 구간을 읽으면 진다. */
        void applyCopies( const FakeRHICommandList& list )
        {
            for ( const FakeRHICommandList::BufferCopy& copy : list._listBufferCopy )
            {
                SW_REQUIRE_TRUE( copy._sourceOffset + copy._sizeBytes <= getContentBytes( copy._source ) );
                // 도착 칸을 먼저 만든다 — 맵에 새 버퍼가 들어오면 원본 참조가 옮겨질 수 있다.
                vector<uint8>& listDestination = _mapContent[copy._destination];
                const size_t   endByte         = static_cast<size_t>( copy._destinationOffset + copy._sizeBytes );
                if ( listDestination.size() < endByte )
                    listDestination.resize( endByte );
                const vector<uint8>& listSource = _mapContent.find( copy._source )->second;
                Memory::copy( listDestination.data() + copy._destinationOffset, listSource.data() + copy._sourceOffset, static_cast<size_t>( copy._sizeBytes ) );
            }
        }

    protected: // 기반처럼 보호 구역이다
        /** @brief 정점 · 인덱스 버퍼의 첫 내용도 남깁니다(렌더 프록시가 복사 원본이다). 갱신이 아니라 올린 바이트에는 넣지 않습니다. */
        RHIBufferHandle createBufferNative( const RHIBufferDesc& desc ) override
        {
            const RHIBufferHandle buffer    = FakeRHIDevice::createBufferNative( desc );
            const bool            bGeometry = desc._type == RHIBufferType::Vertex || desc._type == RHIBufferType::Index;
            if ( bGeometry && desc._pInitialData != nullptr )
            {
                const uint8* const pBytes = static_cast<const uint8*>( desc._pInitialData );
                _mapContent[buffer].assign( pBytes, pBytes + desc._sizeBytes );
            }
            return buffer;
        }
        RHISubmitResult updateBufferRegionsNative( const RHICheckedBufferRegions& regions ) override
        {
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
