/**
 * @file RHITextureTransferUtil.h
 * @brief 텍스처 전송(업로드 · 구간 갱신 · 되읽기)을 스테이징 구간을 잡은 뒤 큐에 내기까지, 그리고 되읽기를 폴링 · 가져가기 · 버리기까지의 순서를 한 곳에 둡니다.
 * @details 실패 갈래마다 스테이징 구간을 돌려줘야 하고(놓치면 링이 샌다), 업로드는 제출 시리얼을 구간에 붙인 뒤에 레코드를 고쳐야 하며
 *          (앞서면 폴링이 끝나지 않은 전송을 끝났다고 본다), 되읽기는 구간을 결과를 가져가거나 버릴 때까지 쥔다(버릴 때 복사가 아직 돌면 시리얼을 붙여
 *          워터마크 뒤에 돌아오게 한다). 폴링 · 가져가기 · 버리기의 판정 · 세대 검사 · 보관표 꺼내기 · 오류 로그는 다섯 백엔드가 같다. 그 순서를 템플릿이 지킨다.
 *          백엔드는 작업을 열어 넘기고, 네이티브 기록 · 큐 제출 · 레코드 갱신, 끝난 전송 걷기(펜스 확인), 맵 · 행 복사, 구간 놓기만 훅으로 준다.
 *          언리얼 `FRHICommandListImmediate::UpdateTexture2D` 뒤의 업로드 배처와 `FRHIGPUTextureReadback`(스테이징 + 펜스 + 나중에 Lock)과 같은 자리다(기억에 의존한 비교).
 */
#pragma once
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Rendering/Graphics/RHI/Transfer/RHIStagingAllocator.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHITransferSerials.h"

namespace sw
{
    /**
     * @class RHITextureTransferUtil
     * @brief 스테이징 구간 @p span 을 쥔 전송 하나를 큐에 냅니다. 업로드는 소스를 이미 구간에 복사했다(계약 1).
     */
    class SW_API RHITextureTransferUtil
    {
    public:
        /**
         * @brief 업로드: 부르는 쪽이 연 작업 @p job 에 기록하고(@p recordFunction), 내고(@p submitFunction → 시리얼, 0 이면 실패), 구간에 시리얼을 붙인 뒤 @p commitFunction( serial ) 로 레코드를 고칩니다.
         * @param bOpened 작업을 열었는지입니다. 거짓이거나 제출이 실패하면 구간을 돌려주고 `Rejected` 다.
         * @details 열기를 훅으로 받지 않는다 — 큐 제출 잠금이 필요한 백엔드(Vulkan `_transferMutex`)는 부르기 전에 잡아 두는데, 훅 안의 열기는 그 잠금을 쥐었는지 clang 이 보지 못한다.
         */
        template <typename TJob, typename TRing, typename FnRecord, typename FnSubmit, typename FnCommit>
        static RHITransferSubmit runJob( TRing& ring, RHIStagingSpan& span, RHITransferSerials& serials, TJob& job, bool bOpened, FnRecord&& recordFunction, FnSubmit&& submitFunction,
                                         FnCommit&& commitFunction )
        {
            return run( ring, span, serials, true, job, bOpened, recordFunction, submitFunction, commitFunction );
        }

        /**
         * @brief 되읽기: `runJob` 과 같은 순서지만 구간에 시리얼을 붙이지 않습니다 — 결과가 가져갈 때까지 구간에 남아야 한다.
         *        @p commitFunction( serial ) 이 보관표에 구간을 옮긴다(`std::move`). 구간은 `releaseTakenReadback` · `releaseDiscardedReadback` 가 돌려준다.
         */
        template <typename TJob, typename TRing, typename FnRecord, typename FnSubmit, typename FnCommit>
        static RHITransferSubmit runReadbackJob( TRing& ring, RHIStagingSpan& span, RHITransferSerials& serials, TJob& job, bool bOpened, FnRecord&& recordFunction,
                                                 FnSubmit&& submitFunction, FnCommit&& commitFunction )
        {
            return run( ring, span, serials, false, job, bOpened, recordFunction, submitFunction, commitFunction );
        }

        /**
         * @brief 가져간 되읽기의 구간을 돌려줍니다(복사는 끝났다 — 가져가기는 `Ready` 뒤에만 된다).
         * @details 링 구간으로 받는 세 백엔드(Vulkan · DX12 · GL)가 같이 쓴다. DX11 은 D3D11 이 텍스처를 버퍼로 복사하지 못해 되읽기마다 스테이징 텍스처이고
         *          COM 참조가 GPU 가 끝날 때까지 붙든다. WebGPU 는 되읽기마다 버퍼이고 버릴 때 매핑 콜백이 놓는다 — 둘 다 "끝나기 전에 다시 쓰지 않는다" 를 자원 수명이 지킨다.
         */
        static void releaseTakenReadback( RHIStagingAllocator& allocator, RHIStagingSpan&& span ) { allocator.free( std::move( span ) ); }

        /** @brief 버린 되읽기의 구간을 돌려줍니다. 복사가 아직 돌면 시리얼을 붙여 워터마크가 지난 뒤에 돌아오게 한다(다음 되읽기가 같은 자리를 받지 않는다). */
        static void releaseDiscardedReadback( RHIStagingAllocator& allocator, RHIStagingSpan&& span, const RHITransferSerials& serials, uint64 serial )
        {
            if ( serials.isComplete( serial ) )
                allocator.free( std::move( span ) );
            else
                allocator.markSubmitted( std::move( span ), serial );
        }

        /**
         * @brief `IRHIDevice::pollTransfer` 의 몸통입니다. `Pending` 이면 @p retireFunction 로 끝난 전송을 한 번 걷고 다시 판정합니다.
         * @details 제출은 이미 큐에 났으므로 프레임을 돌리지 않아도 되풀이하면 끝에 이른다(계약 7). @p retireFunction 가 false 면 이번에는 GPU 에 묻지 못했으니 `Pending` 이다
         *          (GL 은 컨텍스트를 기다리며 빌리지 않는다(계약 4), DX11 은 즉시 컨텍스트가 없다). 장치 손실을 알게 되면 훅이 `reportDeviceLost` 하고 true 를 준다(다시 판정하면 `Failed`).
         */
        template <typename FnRetire>
        [[nodiscard]] static AsyncLoadState pollTransfer( const RHITransferSerials& serials, RHITransferTicket ticket, FnRetire&& retireFunction )
        {
            const AsyncLoadState status = serials.classify( ticket );
            if ( status != AsyncLoadState::Pending )
                return status;
            if ( retireFunction() == false )
                return AsyncLoadState::Pending;
            return serials.classify( ticket );
        }

        /**
         * @brief `IRHIDevice::takeTextureReadback` 의 몸통입니다. @p state(그 티켓의 `pollTransfer`)가 `Ready` 이고 보관표에 있으면 꺼내 @p readFunction( payload ) 에 넘깁니다.
         * @details 두 실패(아직 안 끝남 · 되읽기 티켓이 아님)의 로그는 여기 한 곳에서 백엔드 이름 @p pBackendName 과 함께 남긴다.
         *          @p readFunction 는 맵 · 행 복사와 구간 놓기를 하고 성공 여부를 준다. 네이티브가 D24 를 그대로 주는 백엔드(DX11 · DX12 · Vulkan)는 float 변환도 한다.
         */
        template <typename Payload, typename FnRead>
        [[nodiscard]] static bool takeReadback( AsyncLoadState state, RHIPendingReadbackTable<Payload>& table, RHITransferTicket ticket, const utf8* pBackendName, FnRead&& readFunction )
        {
            if ( state != AsyncLoadState::Ready )
            {
                reportReadbackNotCompleted( ticket, pBackendName );
                return false;
            }
            Payload payload{};
            if ( table.take( ticket._serial, payload ) == false )
            {
                reportNotPendingReadback( ticket, pBackendName );
                return false;
            }
            return readFunction( payload );
        }

        /**
         * @brief `IRHIDevice::discardTextureReadback` 의 몸통입니다. 이 장치 세대의 티켓이고 보관표에 있으면 꺼내 @p releaseFunction( payload ) 로 놓습니다.
         * @details 다른 세대 · 업로드 티켓 · 이미 가져감 · 버림은 계약상 아무 일도 하지 않는다. 진행 중인 복사가 쓰는 자원을 언제 놓을지는 훅이 정한다
         *          (링 구간은 `releaseDiscardedReadback`, DX11 스테이징 텍스처는 COM 참조, WebGPU 는 매핑 콜백이 놓도록 표에 되넣는다).
         */
        template <typename Payload, typename FnRelease>
        static void discardReadback( const RHITransferSerials& serials, RHIPendingReadbackTable<Payload>& table, RHITransferTicket ticket, FnRelease&& releaseFunction )
        {
            if ( ticket._deviceGeneration != serials.getGeneration() )
                return;
            Payload payload{};
            if ( table.take( ticket._serial, payload ) == false )
                return;
            releaseFunction( payload );
        }

    private:
        static void reportReadbackNotCompleted( RHITransferTicket ticket, const utf8* pBackendName );
        static void reportNotPendingReadback( RHITransferTicket ticket, const utf8* pBackendName );

        template <typename TJob, typename TRing, typename FnRecord, typename FnSubmit, typename FnCommit>
        static RHITransferSubmit run( TRing& ring, RHIStagingSpan& span, RHITransferSerials& serials, bool bReleaseSpanAtSerial, TJob& job, bool bOpened, FnRecord& recordFunction,
                                      FnSubmit& submitFunction, FnCommit& commitFunction )
        {
            if ( bOpened == false )
            {
                ring.getAllocator().free( std::move( span ) );
                return RHITransferSubmit::makeRejected();
            }
            recordFunction( job );
            const uint64 serial = submitFunction( job );
            if ( serial == 0 )
            {
                ring.getAllocator().free( std::move( span ) );
                return RHITransferSubmit::makeRejected();
            }
            if ( bReleaseSpanAtSerial )
                ring.getAllocator().markSubmitted( std::move( span ), serial );
            commitFunction( serial ); // 되읽기는 여기서 구간을 보관표로 옮긴다 — 이 뒤로 @p span 을 만지지 않는다
            return serials.makeAccepted( serial );
        }
    };
} // namespace sw
