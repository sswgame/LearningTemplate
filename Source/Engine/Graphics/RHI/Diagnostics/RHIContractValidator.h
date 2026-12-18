/**
 * @file RHIContractValidator.h
 * @brief RHI 공통 입구가 호출마다 보는 계약 검사입니다(업로드 · 되읽기 차례, 한 프레임 상수 버퍼 이중 쓰기). 장치가 하나 든다.
 * @details 공통 입구(장치 · 문맥 · 팩토리 · 상수 버퍼 풀)는 사실 하나를 한 줄로 넘기고, 배포 구성이면 무엇을 할지는 이 형식이 정한다. 입구마다 구성 갈래를 두지 않는다.
 *          배포 구성이 적는 사실은 하나다. 이번 프레임이 기록한 텍스처(`recordTextureUse`)로, 장치가 되읽기를 거절하는 데 쓴다(`IRHIDevice::acceptTextureReadback`).
 *          나머지 입구는 배포 구성에서 인라인 빈 함수라 부르는 비용이 없다. 언리얼 RHI Validation(`FValidationRHI`, `-rhivalidation`) 자리이고, 살아 있는 장치에서 한 번 돌려 보는
 *          개발 명령 `gpu.rhicontract`(`RHIContractCheck`)와는 따로다.
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_set.h"

#include "Engine/Graphics/RHI/Diagnostics/RHIUploadLog.h"
#include "Engine/Graphics/RHI/RHIHandle.h"

namespace sw
{
    class RHIDrawDiagnostics;

    /**
     * @class RHIContractValidator
     * @brief 파일 머리말 참고. 검사는 `kEnabled`(배포가 아닌 구성)일 때만 돈다(텍스처 쓰임 기록은 늘). 아무 스레드에서 불러도 된다(로그마다 잠근다).
     */
    class SW_API RHIContractValidator
    {
    public:
        /** @brief 검사를 도는 구성인가. 배포 구성은 텍스처 쓰임 밖의 사실을 적지 않는다. */
        static constexpr bool kEnabled = build::kShipping == false;

        /** @brief 장치가 프레임을 엽니다(`IRHIDevice::beginFrame`). @p bFrameStarted 가 거짓이면(그리지 않는 프레임) 쓰임 기록을 열지 않는다. */
        void beginFrame( bool bFrameStarted )
        {
            if ( bFrameStarted )
                _textureUploads.beginFrame();
            if constexpr ( kEnabled )
            {
                beginConstantBufferFrame();
                if ( bFrameStarted )
                    _bufferUploads.beginFrame();
            }
        }
        /** @brief 장치가 프레임을 닫습니다(`IRHIDevice::endFrame`). */
        void endFrame()
        {
            _textureUploads.endFrame();
            if constexpr ( kEnabled )
                _bufferUploads.endFrame();
        }

        /** @brief 놓은 버퍼를 기록에서 뺍니다(`IRHIDevice::releaseHandle`). */
        void removeBuffer( RHIBufferHandle buffer )
        {
            if constexpr ( kEnabled )
                _bufferUploads.remove( buffer );
        }
        /** @brief 놓은 텍스처를 기록에서 뺍니다(`IRHIDevice::releaseHandle`). */
        void removeTexture( RHITextureHandle texture ) { _textureUploads.remove( texture ); }
        /** @brief 버퍼를 내용과 함께 만들었다고 적습니다(`IRHIDevice` 의 생성 입구). */
        void recordBufferContent( RHIBufferHandle buffer )
        {
            if constexpr ( kEnabled )
                _bufferUploads.recordContent( buffer );
        }
        /** @brief 이번 프레임이 버퍼의 전이 · 복사를 기록했다고 적습니다(`IRHICommandContext`). */
        void recordBufferUse( RHIBufferHandle buffer )
        {
            if constexpr ( kEnabled )
                _bufferUploads.recordUse( buffer );
        }
        /**
         * @brief 이번 프레임이 텍스처의 전이 · 복사 · 렌더 타깃을 기록했다고 적습니다(`IRHICommandContext`).
         * @details 배포 구성도 적는다(명령마다 잠금 하나와 집합 넣기 하나). 되읽기 차례(`hasRecordedTextureUse`)가 배포 구성에서 거절할 사실이다.
         */
        void recordTextureUse( RHITextureHandle texture ) { _textureUploads.recordUse( texture ); }
        /** @brief 열린 프레임이 @p texture 의 전이 · 복사 · 렌더 타깃을 기록했으면 true 입니다. 배포 구성도 답한다(`IRHIDevice::acceptTextureReadback`). */
        [[nodiscard]] bool hasRecordedTextureUse( RHITextureHandle texture ) const { return _textureUploads.hasRecordedUse( texture ); }
        /**
         * @brief 상수 버퍼 구간(@p buffer, @p offset) 쓰기를 적습니다. 이번 프레임에 이미 쓴 구간이면 @p diagnostics 로 알린다(앞 드로우가 이 값을 읽게 된다).
         * @details 쓰기 길은 둘이다 — 기록 경로(`IRHICommandContext::updateConstantBuffer`, 오프셋 0)와 페이지 구간(`ConstantBufferPagePool::write`).
         *          DX12 · Vulkan · GL 은 쓰기가 버퍼의 이번 프레임 슬롯 하나에 가고 WebGPU 의 구간 쓰기는 큐에 먼저 나가므로, 같은 구간을 두 번 쓰면 앞 드로우도 마지막 값을 읽는다
         *          (DX11 의 Map 만 판을 나눈다). 구간은 쓸 때마다 새로 받아(언리얼 `RHIUpdateUniformBuffer` 의 새 할당) 두 번째 쓰기가 없어야 하고, 풀이 칸을 너무 일찍 다시 내주면 여기서 드러난다.
         * @return 이번 프레임에 처음 쓴 구간이면 true(배포 구성은 늘 true). 알림은 여기서 내므로 부르는 쪽은 버려도 된다.
         */
        bool recordConstantBufferWrite( RHIBufferHandle buffer, uint32 offset, const RHIDrawDiagnostics& diagnostics )
        {
            if constexpr ( kEnabled )
                return recordConstantBufferWriteInternal( buffer, offset, diagnostics );
            return true;
        }
        /** @brief 버퍼 갱신이 다른 스레드가 기록하는 프레임이 쓰는 버퍼로 가면 멈추고, 그 버퍼에 내용이 올라갔다고 적습니다(`IRHIDevice::routeBufferUpload` 의 기록 길). */
        void recordBufferUpload( RHIBufferHandle buffer, const utf8* pWhat )
        {
            if constexpr ( kEnabled )
                recordBufferUploadInternal( buffer, pWhat );
        }
        /** @brief 장치가 받은 텍스처 쓰기 전송의 차례를 보고 내용이 올라갔다고 적습니다(`IRHIDevice::acceptTextureUpload`). 그래프 기록 중의 다시 쓰기는 장치가 이미 거절했다. */
        void recordTextureUpload( RHITextureHandle texture, const utf8* pWhat )
        {
            if constexpr ( kEnabled )
                recordTextureUploadInternal( texture, pWhat );
        }
        /** @brief 버퍼 쓰임 기록입니다(단위 테스트가 판정을 직접 본다). */
        RHIUploadLog<RHIBufferHandle>& getBufferUploadLog() { return _bufferUploads; }
        /** @brief 텍스처 쓰임 기록입니다(단위 테스트가 판정을 직접 본다). */
        RHIUploadLog<RHITextureHandle>& getTextureUploadLog() { return _textureUploads; }

    private:
        /** @brief 상수 버퍼에서 쓴 자리입니다 — 버퍼와 그 안의 오프셋. */
        struct ConstantBufferRange
        {
            RHIBufferHandle _buffer{ 0 };
            uint32          _offset{ 0 };

            bool   operator==( const ConstantBufferRange& other ) const { return _buffer == other._buffer && _offset == other._offset; }
            uint64 computeHash() const;
        };

        void beginConstantBufferFrame();
        bool recordConstantBufferWriteInternal( RHIBufferHandle buffer, uint32 offset, const RHIDrawDiagnostics& diagnostics );
        void recordBufferUploadInternal( RHIBufferHandle buffer, const utf8* pWhat );
        void recordTextureUploadInternal( RHITextureHandle texture, const utf8* pWhat );

    private:
        RHIUploadLog<RHIBufferHandle>                               _bufferUploads;                        ///< 지금 기록하는 프레임이 쓰는 버퍼
        RHIUploadLog<RHITextureHandle>                              _textureUploads;                       ///< 지금 기록하는 프레임이 쓰는 텍스처(쓰임은 배포 구성도 적는다)
        unordered_set<ConstantBufferRange> _setConstantBufferWrites SW_GUARDED_BY( _constantBufferMutex ); ///< 이번 프레임에 쓴 상수 버퍼 구간(병렬 기록 워커가 함께 적는다)
        mutex                                                       _constantBufferMutex;
    };
} // namespace sw
