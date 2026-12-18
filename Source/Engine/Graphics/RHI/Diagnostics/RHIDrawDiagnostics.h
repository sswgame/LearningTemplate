/**
 * @file RHIDrawDiagnostics.h
 * @brief 백엔드가 드로우를 기록하다 만난 잘못된 바인딩을 다섯 백엔드가 같은 판정과 같은 문구로 알리는 곳입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Container/string.h"

#include "Engine/Graphics/RHI/RHIHandle.h"

namespace sw
{
    class IRHIDevice;

    struct RHIGeometryBindings;
    struct RHIVertexLayout;

    /**
     * @class RHIDrawDiagnostics
     * @brief 드로우 기록의 진단입니다. 판정은 백엔드가, 알림 문구와 횟수 제한은 여기가 맡습니다. 디바이스가 하나씩 든다(`IRHIDevice::getDrawDiagnostics`).
     * @details 횟수는 디바이스마다 센다 — 백엔드를 바꾸면(새 디바이스) 다시 처음부터 센다. 예전의 백엔드 이름 → 횟수 정적 맵 대신 디바이스 멤버다
     *          (언리얼도 RHI 검증 상태를 동적 RHI 객체가 든다). 기록 스레드가 여럿이라 횟수는 원자값이고, 알림은 잘못된 드로우를 만난 경로에서만 부른다.
     *          알림이 진단 상태(횟수)만 바꾸므로 const 로 부른다(`IRHICommandContext::isDrawAllowed` 가 const 다).
     */
    class SW_API RHIDrawDiagnostics
    {
    public:
        /** @brief 처음 이만큼만 로그를 남기고 그 뒤는 세기만 합니다(프레임마다 수천 줄이 쌓이지 않게). */
        static constexpr uint32 kMaxReportedDraw = 8;

        /** @param owner 알림 줄에 백엔드 이름(`IRHIDevice::getBackendName`)을 붙일 디바이스 — 생성자에서는 이름을 읽지 않는다(가상 함수). */
        explicit RHIDrawDiagnostics( const IRHIDevice& owner );
        RHIDrawDiagnostics( const RHIDrawDiagnostics& )            = delete;
        RHIDrawDiagnostics& operator=( const RHIDrawDiagnostics& ) = delete;

        /**
         * @brief 드로우가 설정한 메시 정점 버퍼가 해제돼 핸들로 찾을 수 없어 그 드로우를 버렸음을 알립니다.
         * @details 다섯 백엔드 모두 그 드로우를 버린다. 다른 버퍼나 직전 드로우의 버퍼로 대신 그리지 않는다.
         */
        void reportDestroyedVertexBuffer( RHIBufferHandle handle ) const;
        /** @brief 렌더 패스가 열려 있지 않아 그 드로우를 버렸음을 알립니다(패스 밖 드로우가 없는 백엔드 — Vulkan). 열린 패스를 무언가가 닫았거나 패스를 열지 않고 그렸다. */
        void reportDrawWithoutRenderPass() const;
        /** @brief 렌더 스레드가 렌더 패스를 연 채로 버퍼를 갱신했음을 알립니다(`IRHIDevice::routeBufferUpload`, 업로드는 그리기 기록 전에). */
        void reportBufferUpdateInsideRenderPass( const utf8* pWhat ) const;
        /** @brief 패스 밖의 일(@p pOperation — 전이 · 복사 · 디스패치 · 새 패스 열기)이 열린 렌더 패스를 닫았음을 알립니다(`IRHICommandContext::endRenderPassBefore`). 그 패스의 남은 드로우는 빠진다. */
        void reportRenderPassInterrupted( const utf8* pOperation ) const;
        /** @brief 이번 프레임에 이미 쓴 상수 버퍼 구간(@p offset 에서 시작)을 다시 썼음을 알립니다(앞 드로우도 마지막 값을 읽는다 — 드로우마다 다른 값이면 버퍼를 나눈다, `EngineConstantRing`). */
        void reportConstantBufferRewrite( RHIBufferHandle handle, uint32 offset ) const;
        /**
         * @brief 텍스처를 받는 호출(@p pOperation — 렌더 패스 컬러 타깃 · 전이 · 블릿)이 핸들 0 을 받아 그 일을 버렸음을 알립니다(`IRHICommandContext` 가 판정한다).
         * @details 0 은 무효 핸들이다 — 백버퍼는 `kRHIBackBufferTexture` 로 따로 적는다. 0 이 오는 길은 만들지 못한 첨부 · 선언하지 않은 그래프 접근 같은 부르는 쪽의 결함이라
         *          부른 자리를 함께 남긴다. 예전에는 같은 0 이 화면 그리기로 읽혔다.
         */
        void reportNullTexture( const utf8* pOperation ) const;
        /**
         * @brief 렌더 패스가 건 타깃 @p texture 를 그 자리에 쓸 수 없어(@p pReason — 용도 · 백버퍼 칸) 패스를 열지 않았음을 알립니다(`IRHICommandContext::beginRenderPass` 가 판정한다).
         * @details 렌더 타깃 용도 없이 만든 텍스처를 컬러에 걸면 DX11 은 RTV, DX12 는 오프스크린 뷰를 찾지 못해 백엔드마다 다르게 끝났다. 공용 입구가 같은 서술(`RHITextureInfo`)로 거절한다.
         */
        void reportUnusableRenderTarget( RHITextureHandle texture, const utf8* pReason ) const;
        /** @brief 셰이더 슬롯을 범위([@p firstSlot, @p endSlot)) 밖에 걸어 그 바인딩을 버렸음을 알립니다(`IRHICommandContext` 가 판정한다 — 다섯 백엔드가 같다). */
        void reportShaderSlotOutOfRange( const utf8* pOperation, uint32 slot, uint32 firstSlot, uint32 endSlot ) const;
        /** @brief 루트 상수 쓰기가 블록(@p capacity 칸)을 넘어 통째로 버렸음을 알립니다(자르지 않는다). */
        void reportRootConstantsOverflow( const utf8* pOperation, uint32 firstDword, uint32 count, uint32 capacity ) const;
        /**
         * @brief (개발 구성) 드로우 · 디스패치 @p pOperation 이 쓴 루트 상수 칸이 PSO 셰이더의 블록(@p requiredDwords 칸)과 어긋났음을 알립니다. 드로우는 그대로 낸다.
         * @param writtenMask  PSO 를 건 뒤로 쓴 칸의 비트
         * @param mismatchMask 셰이더가 읽는데 쓰지 않은 칸과 블록 밖에 쓴 칸의 비트(`RHIRootConstants::consumeForDraw`)
         */
        void reportRootConstantsMismatch( const utf8* pOperation, uint32 requiredDwords, uint32 writtenMask, uint32 mismatchMask ) const;
        /** @brief 슬롯(@p pKind — "b" · "t" · "u")에 건 번호가 등록되지 않아(해제했거나 다른 종류의 번호다) 그 칸을 비운 채 그립니다. 백엔드가 낼 때 판정한다. */
        void reportDescriptorNotRegistered( const utf8* pKind, uint32 slot, RHIDescriptorIndex index ) const;
        /** @brief 인덱스 드로우에 인덱스 버퍼를 걸지 않아 그 드로우를 버렸음을 알립니다(다섯 백엔드가 같다 — 앞 드로우의 인덱스 버퍼로 그리지 않는다). */
        void reportIndexBufferUnbound() const;
        /** @brief 인덱스 드로우에 건 인덱스 버퍼가 해제돼 핸들로 찾을 수 없어 그 드로우를 버렸음을 알립니다. */
        void reportDestroyedIndexBuffer( RHIBufferHandle handle ) const;

        /**
         * @brief PSO 가 읽는 정점 버퍼 슬롯(@p input 의 슬롯, `RHIShaderRequest::toVertexSlotMask`)에 버퍼가 모두 걸렸고 원소 크기가 PSO 의 메시 정점 형식과 같은지 봅니다.
         *        어긋나면 알리고 false 입니다.
         * @details 다섯 백엔드가 그 드로우를 버린다. 다른 버퍼로 대신 그리지 않는다 — 정점 입력이 없는 셰이더는 입력 레이아웃이 비어 슬롯을 읽지 않으므로
         *          (언리얼의 빈 정점 선언 · Godot 의 빈 정점 포맷) 빈 슬롯은 메시를 걸지 않고 메시 셰이더로 그린 부르는 쪽의 결함이다. 원소 크기가 다르면
         *          메시의 정점 형식과 PSO 의 형식이 다르다(지형 메시를 일반 형식 PSO 로 그렸다) — 그대로 그리면 속성을 엉뚱한 바이트에서 읽는다.
         */
        [[nodiscard]] bool validateVertexSlotsBound( const RHIVertexLayout& input, const RHIGeometryBindings& bindings ) const;

    private:
        /** @brief 횟수를 1 증가시키고 증가 전 값을 돌려줍니다. 장치를 잃었으면 세지 않고 `kMaxReportedDraw` 를 돌려줘 알리지 않게 합니다. */
        uint32 countReport() const;
        /** @brief 알림 하나를 셉니다. 상한 안이면 부른 자리의 콜스택 글을 @p outCallStack 에 담고 true, 넘었으면 false 입니다(그 알림은 남기지 않는다). */
        bool beginReport( string& outCallStack ) const;
        /** @brief 알림 줄에 붙일 백엔드 이름입니다. */
        const utf8* getBackendName() const;

    private:
        const IRHIDevice*      _pOwner;      ///< 이 진단을 든 디바이스(이름만 읽는다)
        mutable atomic<uint32> _reportCount; ///< 지금까지 알린(센) 잘못된 드로우 수 — 진단 상태라 const 알림이 올린다
    };
} // namespace sw
