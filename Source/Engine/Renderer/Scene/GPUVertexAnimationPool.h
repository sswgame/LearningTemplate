/**
 * @file GPUVertexAnimationPool.h
 * @brief 정점 애니메이션(VAT) 테이블들을 구조 버퍼 하나(g_SwVertexAnimation, t10)에 모으는 풀입니다. 렌더 스레드가 소유합니다.
 * @details 테이블은 베이크하고 나면 변하지 않아(`MeshVertexAnimation`) 집합이 바뀔 때만 올립니다. 구간 풀(`GPUSpanPool`)이 테이블마다 구간을 내주어 새로 들어온 테이블의 구간만 올리고, 빠진 테이블의 구간은 미뤄 돌려받습니다(다 차면 크게 다시 만들어 전부 올립니다). 메시마다 헤더 원소(프레임 수, 프레임율, 정점 수,
 *          반복) 하나와 프레임 × 정점 원소가 이어지고, 배치는 헤더 원소 번호를 배치 테이블에 싣습니다(`GPUMeshBatchBinding::_vertexAnimationBase`).
 *          같은 테이블을 나누는 메시들은 한 구간을 씁니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/IdentityToken.h"
#include "Core/Container/vector.h"

#include "Engine/Graphics/RHI/RHIFormat.h"
#include "Engine/Graphics/RHI/RHIStructuredBuffer.h"
#include "Engine/Renderer/Scene/GPUSpanPool.h"

namespace sw
{
    struct MeshVertexAnimation;

    class IRHIDevice;
    class RHIUploadPhase;
    class Mesh;

    /**
     * @class GPUVertexAnimationPool
     * @brief VAT 가 걸린 메시들의 테이블을 한 버퍼에 이어 붙입니다.
     */
    class SW_API GPUVertexAnimationPool
    {
    public:
        /** @brief 풀에 없는 메시가 받는 값입니다(셰이더의 kInvalidIndex). */
        static constexpr uint32 kInvalidBase = constant::invalid_index::kUint32;

        GPUVertexAnimationPool()                                           = default;
        ~GPUVertexAnimationPool()                                          = default;
        GPUVertexAnimationPool( const GPUVertexAnimationPool& )            = delete;
        GPUVertexAnimationPool& operator=( const GPUVertexAnimationPool& ) = delete;

        /**
         * @brief VAT 가 걸린 메시 목록으로 풀을 맞춥니다. 목록(메시마다 내용 토큰)이 그대로면 아무것도 하지 않습니다.
         * @param listMesh 소유하지 않는 포인터들입니다. 스냅샷 배치가 소유권을 보관하는 동안만 유효합니다. VAT 가 없는 메시는 건너뜁니다.
         */
        void rebuild( const RHIUploadPhase& phase, const vector<Mesh*>& listMesh );
        /** @brief 메시의 헤더 원소 번호입니다. 풀에 없으면 `kInvalidBase` 입니다. */
        uint32 getBaseOf( const Mesh* pMesh ) const;
        /** @brief 테이블 버퍼입니다. 정점 셰이더가 SRV 로 읽습니다. */
        const RHIStructuredBuffer& getBuffer() const { return _table; }
        /** @brief 테이블의 단어(uint32) 수(구간 할당기 용량)입니다. 셰이더의 범위 검사 값입니다. */
        uint32 getWordCount() const { return _spans.getAllocator( 0 ).getCapacity(); }
        /** @brief 업로드한 테이블 수입니다(같은 테이블을 나누는 메시는 하나로 셉니다). */
        uint32 getAnimationCount() const { return static_cast<uint32>( _spans.getEntries().size() ); }
        /** @brief 버퍼를 놓습니다. */
        void release( IRHIDevice* pDevice );

    private:
        /// @brief 풀 상한(단어 수, 단어 하나 = 4바이트이며 256MB)입니다. 넘는 테이블은 싣지 않고 오류를 남기며 그 메시는 그리지 않습니다(바인드 포즈로 대신 그리지 않는다).
        static constexpr uint32 kMaxWordCount = 64u * 1024u * 1024u;
        /// @brief 버퍼의 최소 용량(단어 수, 64KB)입니다. 작은 테이블 하나가 들어올 때마다 다시 만들지 않게 합니다(정점 풀 · 모프 풀의 최소 용량과 같은 자리).
        static constexpr uint32 kMinWordCount = 16u * 1024u;

        /**
         * @brief 구간 풀 정책입니다. 테이블 내용 토큰(`MeshVertexAnimation::_contentID`)마다 구간 하나(머리 단어 + 원소 단어)입니다.
         * @details 키가 테이블 주소면 지운 테이블 자리에 새로 생긴 테이블을 옛 것으로 보고 옛 구간을 내준다(ABA). 언리얼은 `FObjectKey`(객체 번호 + 일련번호), 유니티는 세션 안에서
         *          다시 쓰지 않는 InstanceID 로 GPU 상주 자원의 주인을 가리킨다. 여기서는 표가 만들 때 받는 토큰이 그 자리다.
         */
        struct SpanPolicy
        {
            using Key = IdentityToken;
            struct Payload
            {
                const MeshVertexAnimation* _pAnimation{ nullptr }; ///< 이번 `rebuild` 에서 본 표(그 호출 동안만 따라간다)
            };
            static constexpr uint32 kSpanCount      = 1u;
            static constexpr uint32 kAllocatorCount = 1u;
            static constexpr uint32 getAllocatorOf( uint32 ) { return 0u; }
        };
        using SpanPool = GPUSpanPool<SpanPolicy>;
        using Entry    = SpanPool::Entry;

        /** @brief 테이블 하나(머리 단어 + 원소)를 @p base 에 올리고 결과를 `_uploadRetry` 에 적습니다. */
        void uploadEntry( const RHIUploadPhase& phase, const MeshVertexAnimation& animation, uint32 base );
        /** @brief 새 버퍼를 만들고 살아 있는 테이블을 앞에서부터 다시 올립니다. 못 만들면 자리를 모두 지우고 다음 rebuild 가 다시 시도한다. */
        void repack( const RHIUploadPhase& phase );

    private:
        RHIStructuredBuffer   _table;
        SpanPool              _spans;              ///< 테이블 내용 토큰 → 구간(집합 비교 · 펜스 지연 반납 · 다시 꾸릴 용량)
        vector<IdentityToken> _listBuiltContentID; ///< 지난 rebuild 의 메시 내용 토큰(받은 그대로, VAT 없는 메시 포함)
        RHIRetryTracker<>     _uploadRetry;        ///< `Busy` 로 못 올린 테이블이 있으면 다음 rebuild 가 목록이 같아도 다시 꾸린다
    };
} // namespace sw
