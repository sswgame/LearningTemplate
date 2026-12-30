/**
 * @file FakeBindlessFactory.h
 * @brief bindless 표와 전송만 흉내 내는 가짜 장치입니다. 텍스처 번호를 보는 테스트(텍스처 SRV 안정성 · 머티리얼 텍스처 표지)가 함께 쓴다.
 * @details 표는 (번호, 텍스처) 목록이다. 예약한 번호는 살리기 전에는 산 칸이 아니다(`rebindBindlessTexture` 가 거절한다). 실제 등록표(`RHIBindlessRegistry`)와 같다.
 *          나머지 가상 함수는 쓰이지 않는다(호출되면 0 · false).
 */
#pragma once
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferDesc.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferSlice.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHICheckedTextureUpload.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHITransferTicket.h"

#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"

namespace sw
{
    namespace test
    {
        class FakeBindlessFactory final : public FakeRHIDevice
        {
        public:
            static constexpr uint32 kDeviceGeneration = 1;

            struct Slot
            {
                RHITextureSRVIndex _index{ kInvalidDescriptorIndex };
                RHITextureHandle   _texture{ 0 };
            };

            vector<Slot>               _listLive;     ///< 산 칸
            vector<RHITextureSRVIndex> _listReserved; ///< 예약했고 아직 살리지 않은 번호
            uint32                     _nextIndex{ 1 };
            uint64                     _nextTexture{ 1 }; ///< 다음에 낼 텍스처 핸들의 packed 값
            uint64                     _nextSerial{ 1 };
            AsyncLoadState             _finalStatus{ AsyncLoadState::Ready }; ///< 모든 전송의 결과
            vector<RHITextureDesc>     _listDesc;                             ///< 만든 텍스처의 서술(칸 = packed 핸들 - 1). 업로드 검사가 이 모양을 본다
            uint32                     _unregisterCount{ 0 };
            Delegate<void()>           _onNextTextureCreate;       ///< 다음 텍스처를 만드는 도중에 한 번 부른다(업로드와 겹친 다른 요청을 흉내 낸다)
            uint32                     _reserveCount{ 0 };         ///< 번호 예약 수
            uint32                     _reserveHeldLockDepth{ 0 }; ///< 예약하는 동안 이 스레드가 쥔 `mutex` · `spin_lock` 수의 최대(검사 구성만 센다). 장치 호출은 잠금 밖이라 0 이어야 한다
            Delegate<void()>           _onReserve;                 ///< 번호를 예약하는 동안 부른다(테스트가 여기서 캐시를 다시 읽는다 — 캐시 잠금을 쥐었으면 재잠금 검사가 멈춘다)

            vector<uint32>             _listRegionX;               ///< 받은 구간 갱신의 x(받은 순서)
            uint32                     _regionRoom{ 0 };           ///< 더 받을 수 있는 구간 갱신 수. 다 쓰면 `Busy` 다(스테이징이 찬 것을 흉내 낸다)

            /** @brief 번호 @p index 가 가리키는 텍스처입니다(산 칸이 아니면 0). */
            RHITextureHandle findTexture( RHITextureSRVIndex index ) const
            {
                for ( const Slot& slot : _listLive )
                {
                    if ( slot._index == index )
                        return slot._texture;
                }
                return nullptr;
            }

            // 기반에서 공개인 전송 훅
            AsyncLoadState pollTransfer( RHITransferTicket ) override { return _finalStatus; }
            bool           takeTextureReadback( RHITransferTicket, vector<uint8>& ) override { return false; }
            void           discardTextureReadback( RHITransferTicket ) override {}

        protected: // 나머지 훅은 기반처럼 보호 구역이다(테스트는 `RHIDeviceTestAccess` 로 부른다)
            RHITextureHandle createTextureNative( const RHITextureDesc& desc ) override
            {
                _listDesc.push_back( desc );
                const Delegate<void()> onCreate = std::move( _onNextTextureCreate );
                _onNextTextureCreate            = nullptr;
                if ( onCreate.isBound() )
                    onCreate();
                return RHITextureHandle{ _nextTexture++ };
            }
            RHITransferSubmit submitTextureUploadNative( const RHICheckedTextureUpload& ) override { return RHITransferSubmit::makeAccepted( _nextSerial++, kDeviceGeneration ); }

            RHITextureSRVIndex registerBindlessTextureNative( RHITextureHandle texture ) override
            {
                const RHITextureSRVIndex index{ _nextIndex++ };
                _listLive.push_back( Slot{ index, texture } );
                return index;
            }
            bool rebindBindlessTextureNative( RHITextureSRVIndex index, RHITextureHandle texture ) override
            {
                for ( Slot& slot : _listLive )
                {
                    if ( slot._index != index )
                        continue;
                    slot._texture = texture;
                    return true;
                }
                return false;
            }
            RHITextureSRVIndex reserveBindlessTextureIndexNative() override
            {
                ++_reserveCount;
                _reserveHeldLockDepth = MathUtil::max( _reserveHeldLockDepth, LockDiagnostics::getHeldLockDepth() );
                if ( _onReserve.isBound() )
                    _onReserve();
                const RHITextureSRVIndex index{ _nextIndex++ };
                _listReserved.push_back( index );
                return index;
            }
            bool activateReservedBindlessTextureNative( RHITextureSRVIndex index, RHITextureHandle texture ) override
            {
                for ( size_t at = 0; at < _listReserved.size(); ++at )
                {
                    if ( _listReserved[at] != index )
                        continue;
                    _listReserved.erase( _listReserved.begin() + static_cast<ptrdiff_t>( at ) );
                    _listLive.push_back( Slot{ index, texture } );
                    return true;
                }
                return false;
            }
            bool unregisterBindlessTextureNative( RHITextureSRVIndex index ) override
            {
                for ( size_t at = 0; at < _listLive.size(); ++at )
                {
                    if ( _listLive[at]._index != index )
                        continue;
                    _listLive.erase( _listLive.begin() + static_cast<ptrdiff_t>( at ) );
                    ++_unregisterCount;
                    return true;
                }
                return false;
            }

            bool                   pollTextureTransferReadyNative() override { return true; }
            RHITransferSubmit      submitTextureRegionUploadNative( const RHICheckedTextureRegionUpload& upload ) override
            {
                if ( _regionRoom == 0 )
                    return RHITransferSubmit::makeBusy();
                --_regionRoom;
                _listRegionX.push_back( upload.getRegion()._x );
                return RHITransferSubmit::makeAccepted( _nextSerial++, kDeviceGeneration );
            }
            RHITransferSubmit      submitTextureReadbackNative( const RHICheckedTextureReadback& ) override { return RHITransferSubmit::makeRejected(); }
            RHIPipelineStateHandle createPipelineStateNative( const RHIPipelineStateDesc&, const RHICompiledGraphicsStages& ) override { return nullptr; }
            RHIPipelineStateHandle createComputePipelineStateNative( const RHICompiledShaderStage&, string_view ) override { return nullptr; }
            RHIBufferHandle        createBufferNative( const RHIBufferDesc& ) override { return nullptr; }
            uint64                 findBufferAccessBytesNative( RHIBufferHandle ) const override { return 0; }
            void                   writeConstantBufferSliceNative( const RHICheckedBufferWrite& ) override {}
            RHISubmitResult        updateBufferRegionsNative( const RHICheckedBufferRegions& ) override { return RHISubmitResult::Accepted; }
            [[nodiscard]] bool     readReadbackBufferNative( RHIBufferHandle, uint32, void* ) override { return false; }
            uint64                 findAllocationBytesNative( RHIBufferHandle ) const override { return kRHIMemoryUnknownBytes; }
            uint64                 findAllocationBytesNative( RHITextureHandle, const RHITextureDesc& ) const override { return kRHIMemoryUnknownBytes; }
            bool                   describeTextureNative( RHITextureHandle texture, RHITextureInfo& outInfo ) const override
            {
                const uint64 slot = texture.getPacked() - 1;
                if ( texture == nullptr || slot >= _listDesc.size() )
                    return false;
                const RHITextureDesc& desc    = _listDesc[static_cast<size_t>( slot )];
                outInfo._format               = desc._format;
                outInfo._width                = desc._width;
                outInfo._height               = desc._height;
                outInfo._mipLevels            = desc._mipLevels;
                outInfo._arraySize            = desc._arraySize;
                outInfo._dimension            = desc._dimension;
                outInfo._bRenderTarget        = desc._bIsRenderTarget;
                outInfo._bShaderResource      = SW_TRUE;
                outInfo._bUnorderedAccess     = SW_TRUE;
                outInfo._bFirstUploadComplete = SW_TRUE;
                return true;
            }
            RHIBufferSRVIndex       registerBindlessBufferSRVNative( RHIBufferHandle ) override { return kInvalidDescriptorIndex; }
            RHIBufferSRVIndex       registerBindlessBufferSRVNative( const RHIBufferSlice& ) override { return kInvalidDescriptorIndex; }
            bool                    unregisterBindlessResourceNative( RHIBufferSRVIndex ) override { return true; }
            RHIUnorderedAccessIndex registerBindlessBufferUAVNative( RHIBufferHandle ) override { return kInvalidDescriptorIndex; }
            RHIUnorderedAccessIndex registerBindlessTextureUAVNative( RHITextureHandle ) override { return kInvalidDescriptorIndex; }
            bool                    unregisterBindlessUAVNative( RHIUnorderedAccessIndex ) override { return true; }

            [[nodiscard]] bool destroyBufferNative( RHIBufferHandle, RHIReleasedResource& ) override { return true; }
            [[nodiscard]] bool destroyTextureNative( RHITextureHandle, RHIReleasedResource& ) override { return true; }
            [[nodiscard]] bool destroyPipelineStateNative( RHIPipelineStateHandle, RHIReleasedResource& ) override { return true; }
        };
    } // namespace test
} // namespace sw
