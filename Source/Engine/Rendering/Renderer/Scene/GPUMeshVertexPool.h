/**
 * @file GPUMeshVertexPool.h
 * @brief 씬의 모든 메시 정점 · 인덱스를 한 정점 버퍼 · 한 인덱스 버퍼에 모으는 풀입니다. 언리얼의 통합 정점 · 인덱스 버퍼 풀에 해당합니다.
 *
 * [무엇을 푸는가]
 * 배치마다 메시가 다르면 드로우마다 정점 버퍼를 갈아 끼워야 하고, 그러면 같은 PSO 의 배치들도 멀티 드로우
 * 하나로 낼 수 없습니다(멀티 드로우 안에서는 바인딩이 바뀌지 않습니다). 배치당 비용은 상태 변경이 아니라
 * 호출 자체입니다(871 배치에서 드로우 루프가 렌더 스레드 프레임의 41%). 호출 수를 줄이려면 정점 · 인덱스 버퍼가
 * 하나여야 합니다.
 *
 * [어떻게]
 * 메시마다 정점 풀과 인덱스 풀에 구간을 하나씩 내주고(`SpanAllocator` 둘) 그 시작을 기억합니다. 정점 버퍼는 [위치 구간][속성 구간]이고
 * (`RHIMeshVertexStreams` — 메시 하나의 정점 버퍼와 같은 모양) 정점 번호가 두 구간에 같은 칸을 가리킵니다. 속성 원소 크기가 형식마다 달라
 * 풀은 정점 형식마다 하나입니다(`GPUScene` 이 형식마다 둔다 — 멀티 드로우는 정점 버퍼가 다르면 어차피 끊긴다). 인덱스는 메시 안 번호 그대로 올리고,
 * 배치의 간접 인자가 `baseVertex = 정점 시작` · `startIndex = 인덱스 시작 + 구간` 입니다. 정점 셰이더의 SV_VertexID 가 baseVertex 를
 * 포함하는지는 API 마다 다릅니다(Vulkan, GL 은 포함, D3D 는 인덱스 값 그대로. binding.hlsli MorphPool::computeElement).
 * 정점 · 인덱스는 메시의 렌더 프록시 버퍼(`MeshRenderData` — 로드 워커가 한 번 올린다)에서 GPU 복사로 옵니다. 프록시가 없는 메시만 CPU 사본을 스테이징으로 올립니다.
 *
 * [인덱스 폭]
 * 풀 인덱스는 uint16 하나입니다. 프록시가 그릴 정점 65536 개 이하의 메시를 uint16 으로 올려 두므로(`MeshAssetFormat::getIndexBytes`) 폭을 바꾸지 않고 그대로 복사합니다.
 * 그보다 큰 메시는 풀에 들지 않고 자기 정점 · 인덱스 버퍼(uint32)로 그립니다. 드로우 하나가 이미 커서 묶어서 줄일 호출이 없고, 한 멀티 드로우에 두 폭을 섞을 수도 없습니다.
 *
 * [깊이 전용 인덱스]
 * 인덱스 버퍼는 둘입니다. 둘째는 위치가 같은 정점을 하나로 바꾼 인덱스(`MeshRenderData::getDepthIndexOffset`)이고 첫째와 자리가 같아, 위치만 쓰는 깊이 · 그림자 패스가 간접 인자를 그대로 쓰면서
 * 정점 셰이더를 덜 돕니다(큐브 24 → 8). GL 간접 그리기가 인덱스 버퍼 오프셋을 받지 못해 한 버퍼의 뒤쪽이 아니라 버퍼를 따로 둡니다. 프록시가 없는 메시는 그릴 인덱스를 그대로 씁니다.
 *
 * [부분 갱신]
 * 메시 집합이 바뀌면 바뀐 메시의 구간만 씁니다(정점 · 인덱스 버퍼 같은 길. 스테이징으로 올리는 메시는 스테이징이 모자라 `Busy` 면 그 메시는 자리를 놓고 다음 update 에 다시 채운다). 들어온 메시는 빈 구간을 받아 그
 * 구간만 올리고, 나간 메시의 구간은 돌려받습니다. 예전에는 집합이 바뀔 때마다 모든 메시를 다시 이어 붙여 버퍼 전체를 올렸습니다 — 월드
 * 스트리밍의 셀 하나, 지형 LOD 교체 하나가 수십 MB 업로드였습니다. 언리얼 GPUScene 이 프리미티브 구간을 `FSpanAllocator` 로 나눠
 * 바뀐 것만 올리는 것과 같은 구조입니다.
 * - 돌려받은 구간은 곧바로 다시 주지 않습니다. 새 메시의 쓰기(DX12 · Vulkan 은 default 힙에 스테이징 복사 + 버퍼 전체 배리어)가 앞 프레임의 읽기 뒤에
 *   오는 것은 그래픽스 큐 순서 덕분이고, 다른 큐(비동기 컴퓨트)가 이 버퍼를 읽으면 그 순서가 없습니다(버퍼 배리어에 범위도 없다). 그래서 `update` 마다 펜스 값을 내고
 *   (`GPUFrameFence::signal`) 그 값을 키로 두었다가, GPU 가 그 펜스를 끝냈다고 디바이스가 알린 뒤에 돌려받습니다(프레임 수로 짐작하지 않는다).
 * - 용량이 모자라거나 조각나 들어갈 자리가 없으면 다시 채웁니다. 더 큰 새 버퍼를 만들어 살아 있는 메시를 앞에서부터 다시 이어 붙입니다
 *   (`repack`). 있던 메시의 정점 · 인덱스는 옛 풀에서 GPU 복사로 옮기고 다시 올리지 않습니다. 새 버퍼는 아무 프레임도 읽지 않으므로 대기 중인 반납도 버립니다. 용량은 1.5 배씩 늘어 드물게만 일어납니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Identity/IdentityToken.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/Core/RHIFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferDesc.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIGeometryBuffer.h"
#include "Engine/Rendering/Renderer/Scene/GPUSpanPool.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IRHICommandList;
    class IRHIDevice;
    class Mesh;
    struct GPUDynamicMesh;      // GPUSceneSnapshot.h
    struct MeshDynamicVertices; // Engine/Rendering/Graphics/Mesh/Mesh.h

    /**
     * @class GPUMeshVertexPool
     * @brief 씬 메시들의 정점 · 인덱스를 한 버퍼씩에 모읍니다. 렌더 스레드가 소유합니다(GPUScene 의 GPU 상태와 같은 규칙).
     */
    REFLECT( DevReflect )
    class SW_API GPUMeshVertexPool
    {
    public:
        REFLECT_BODY( DevReflect );

        /** @brief 풀 안 메시 하나의 자리입니다. 못 들어간 메시는 둘 다 `kInvalidPoolBase` 입니다. */
        struct Placement
        {
            uint32 _baseVertex{ kInvalidPoolBase }; ///< 정점 풀 시작(간접 인자의 baseVertex)
            uint32 _firstIndex{ kInvalidPoolBase }; ///< 인덱스 풀 시작(구간 · LOD 단계의 첫 인덱스를 더해 startIndex)
        };
        /// @brief 풀 인덱스 한 칸의 바이트입니다(uint16).
        static constexpr uint32 kIndexStride = sizeof( uint16 );

        /** @brief @p format 형식의 메시만 담는 풀을 만듭니다. */
        explicit GPUMeshVertexPool( MeshVertexFormat format = MeshVertexFormat::Packed );
        ~GPUMeshVertexPool()                                     = default;
        GPUMeshVertexPool( const GPUMeshVertexPool& )            = delete;
        GPUMeshVertexPool& operator=( const GPUMeshVertexPool& ) = delete;
        /// GPUScene 의 이동 연산이 이 멤버를 옮길 수 있어야 해서 이동은 허용합니다(핸들만 옮깁니다).
        GPUMeshVertexPool( GPUMeshVertexPool&& ) noexcept            = default;
        GPUMeshVertexPool& operator=( GPUMeshVertexPool&& ) noexcept = default;

        /**
         * @brief 이번 프레임의 메시 집합에 풀을 맞춥니다. 프레임마다 한 번 부릅니다(돌려받은 구간의 대기 번호가 이 호출 수입니다).
         * @details 순서가 아니라 집합을 봅니다. 배치 정렬이 바뀌어도 메시가 같으면 아무것도 올리지 않습니다. 항목의 키가 주소가 아니라
         *          내용 토큰(`Mesh::getContentID`)이라, 지워진 자리에 새 메시가 생기거나 정점이 바뀐 메시는 저절로 나간 메시 + 들어온 메시입니다.
         *          예산(@p maxVertexCount — `RenderSettings::_meshPoolMaxVertices`, 인덱스는 그 `kIndicesPerVertex` 배)을 넘는 메시와 그릴 정점이 65536 개를 넘는 메시는 들어가지 못하고 `kInvalidPoolBase` 를 받습니다.
         * @param listMesh 소유하지 않는 포인터들. 스냅샷 배치가 소유권을 보관하는 동안에만 유효합니다.
         * @return 어느 메시의 시작 오프셋이라도 바뀌었으면(들어옴, 나감, 다시 채움) true 입니다. 배치 테이블을 다시 올려야 합니다.
         */
        bool update( IRHIDevice* pDevice, const vector<Mesh*>& listMesh, uint32 maxVertexCount );

        /**
         * @brief 풀에 든 동적 메시의 이번 벌을 그 구간에 덮어 올립니다. `update` 바로 뒤에 부릅니다(동적 메시의 구간은 여기서만 채운다).
         * @details 같은 버퍼에 이미 올린 벌이면 올리지 않는다. 앞 프레임이 읽는 구간을 덮는 순서는 인스턴스 버퍼와 같은 그래픽스 큐 순서가 지킨다
         *          (`fillBufferRegions`). 바뀐 벌을 모두 한 번에 올리며 바이트는 워커가 업로드 메모리에 바로 쓴다. `Busy` 면 다음 프레임에 다시 올리고, 새 구간에 처음 올리는 것이 `Busy` 면 자리를 놓는다.
         *          원천 위치만 든 벌(`Mesh::setDynamicPositions`)은 구간이 새것일 때 첫 기하(UV · 색)만 올리고, 그 뒤로는 바이트를 올리지 않는다 — 위치는 모프 컴퓨트가 편다.
         * @return 벌을 바꿨거나 자리를 놓았으면 true 입니다 — 배치 표의 경계 · 자리를 다시 올려야 합니다.
         */
        bool uploadDynamicVertices( IRHIDevice& device, const vector<GPUDynamicMesh>& listDynamicMesh );

        /** @brief 메시의 풀 자리(정점 · 인덱스 시작)를 반환합니다. 풀에 없으면 둘 다 `kInvalidPoolBase` 입니다. */
        Placement getPlacementOf( const Mesh* pMesh ) const;

        /** @brief 풀 정점 버퍼를 반환합니다. 0 이면 풀이 비어 있습니다. */
        RHIBufferHandle getVertexBuffer() const { return _vertexBuffer._buffer; }
        /** @brief 풀 정점 버퍼에서 속성 구간이 시작하는 바이트입니다(용량 × 12 B). 슬롯 2 를 여기서 건다. */
        uint32 getAttributeOffset() const;
        /** @brief 풀 인덱스 버퍼(uint16, `kIndexStride`)를 반환합니다. 정점 버퍼와 함께 만들고 함께 놓습니다. */
        RHIBufferHandle getIndexBuffer() const { return _arrIndexStream[kDrawIndexStream]._buffer._buffer; }
        /** @brief 깊이 전용 인덱스 버퍼(머리말 [깊이 전용 인덱스])를 반환합니다. 폭 · 메시마다의 자리는 `getIndexBuffer` 와 같습니다. */
        RHIBufferHandle getDepthIndexBuffer() const { return _arrIndexStream[kDepthIndexStream]._buffer._buffer; }

        /** @brief 버퍼를 놓습니다. 디바이스가 바뀌거나 내려갈 때 부릅니다. */
        void release( IRHIDevice* pDevice );

        /**
         * @brief 쌓인 GPU 복사(렌더 프록시 → 풀, 옛 풀 → 새 풀)를 @p cmd 에 기록하고 다 쓴 옛 풀 버퍼를 지연 해제합니다 — 프레임 업로드 단계(실행기가 첫 리스트 앞에 고정으로 부른다).
         * @details 원본은 CopySource, 도착은 CopyDestination 로 옮겨 복사하고 다시 읽기 상태(정점은 VertexOrConstant, 인덱스는 Index)로 돌린다(풀은 CPU 사본 대신 GPU 원본에서 채운다). 쌓인 순서대로 기록한다 —
         *          다시 꾸린 옛 풀이 아직 받지 못한 복사가 새 풀 복사보다 먼저 들어간다.
         */
        void recordPendingCopies( IRHICommandList& cmd, IRHIDevice& device );

    private:
        /** @brief 풀 정점 버퍼의 용량(정점 수)을 반환합니다. */
        FUNCTION( TestCallable )
        uint32 getCapacity() const { return _spans.getAllocator( kVertexSpan ).getCapacity(); }

    private:
        static constexpr uint32 kVertexSpan = 0u; ///< 정점 구간(`Mesh::getDrawVertexCount` 칸)
        static constexpr uint32 kIndexSpan  = 1u; ///< 인덱스 구간(`Mesh::getDrawIndexCount` 를 `kIndicesPerCopyUnit` 배수로 올린 칸)
        /** @brief 구간 풀 정책입니다. 메시 내용 토큰마다 정점 · 인덱스 구간 하나씩, 할당기도 하나씩입니다. */
        struct SpanPolicy
        {
            using Key = IdentityToken;
            struct Payload
            {
                const Mesh*                           _pMesh{ nullptr };    ///< 이번 `update` 에서 본 메시(그 호출 동안만 따라간다 — 쓸기가 못 본 항목을 지운다)
                shared_ptr<const MeshDynamicVertices> _pUploaded;           ///< 동적 메시: 지금 구간에 올라간 벌(새 구간이면 비운다)
                RHIBufferHandle                       _uploadedBuffer{ 0 }; ///< `_pUploaded` 를 올린 풀 버퍼(다시 꾸리면 달라진다)
            };
            static constexpr uint32 kSpanCount      = 2u;
            static constexpr uint32 kAllocatorCount = 2u;
            static constexpr uint32 getAllocatorOf( uint32 span ) { return span; }
        };
        using SpanPool = GPUSpanPool<SpanPolicy>;
        using Entry    = SpanPool::Entry;

        static constexpr uint32 kDrawIndexStream  = 0u;
        static constexpr uint32 kDepthIndexStream = 1u;
        static constexpr uint32 kIndexStreamCount = 2u;
        /// @brief 인덱스 버퍼 하나와 거기에 쌓인 복사입니다. 돌려놓을 상태가 정점 버퍼와 달라 따로 쌓고, 원본 · 도착이 같은 복사가 잇따르게(전이 한 쌍) 버퍼마다 쌓는다.
        struct IndexStream
        {
            RHIGeometryBuffer      _buffer;
            vector<GPUPendingCopy> _listPendingCopy;
        };

        /// @brief 동적 메시 하나의 채울 정점 범위 [`_begin`, `_end`) 입니다(`uploadDynamicVertices`). 구간끼리 쓰는 칸이 겹치지 않는다.
        struct DynamicFillChunk
        {
            const GPUDynamicMesh*     _pDynamicMesh{ nullptr };
            const vector<MeshVertex>* _pListVertex{ nullptr }; ///< 올릴 정점 — 스냅샷이 붙든 벌이거나, 원천 위치만 든 벌이면 메시의 첫 기하
            uint32                    _blockOffset{ 0 };       ///< 업로드 메모리에서 이 메시의 블록([위치 구간][속성 구간])이 시작하는 바이트
            uint32                    _begin{ 0 };
            uint32                    _end{ 0 };
        };

        /// @brief 처음 만드는 풀의 최소 용량(정점 수)입니다. 작은 씬에서 메시 하나 들어올 때마다 다시 채우지 않게 합니다.
        static constexpr uint32 kMinPoolVertices = 64u * 1024u;
        /// @brief 정점 하나당 잡는 인덱스 수입니다. 삼각형 목록 메시는 인덱스가 정점 수와 같고 나눠 쓰는 메시는 대략 그 1.5 ~ 2 배라 3 배를 잡는다.
        static constexpr uint32 kIndicesPerVertex = 3u;
        /// @brief 인덱스 구간의 단위입니다. 버퍼 복사 · 갱신의 자리와 크기는 4 바이트 배수여야 한다(`RHICheckedBufferCopy`).
        static constexpr uint32 kIndicesPerCopyUnit = sizeof( uint32 ) / kIndexStride;

        /**
         * @brief 나가는 항목의 구간에 쌓인 채 기록하지 않은 복사를 버립니다(구간은 구간 풀이 늦게 돌려받는다).
         * @details 그리지 않는 프레임(`FrameRenderer::executePacketWithoutDrawing`)과 시작하지 못한 프레임은 복사를 기록하지 않는다 — 그 사이 구간이 다른 메시에 다시 나가면
         *          뒤늦은 옛 복사가 새 내용(동적 메시의 곧바로 올린 정점)을 덮는다. 남은 복사의 원본 메시는 늘 풀에 든 살아 있는 메시다.
         */
        void dropPlacement( const Entry& entry );
        /** @brief 더 큰 새 버퍼를 만들고 살아 있는 메시를 모두 앞에서부터 다시 이어 붙입니다. */
        void repack( IRHIDevice* pDevice, uint32 maxVertexCount );
        /** @brief 풀 정점 버퍼와 인덱스 버퍼들을 놓습니다(쌓인 복사와 구간은 그대로다). */
        void releaseBuffers( IRHIDevice* pDevice );
        /** @brief 들어온 메시에 구간을 주고 그 메시만 채울 일을 쌓습니다. 자리가 없는 메시가 있으면 false 이고, 부르는 쪽이 다시 채운다(`repack`). */
        [[nodiscard]] bool placeAddedMeshes( IRHIDevice* pDevice );

        /** @brief 메시의 그릴 정점 흐름(LOD 0 뒤에 낮은 단계)을 `_listScratchByte`([위치 구간 @p vertexCapacity 칸][속성 구간])의 @p firstVertex 칸부터 원본에서 바로 씁니다. */
        void writeDrawVertices( const Mesh& mesh, uint32 firstVertex, uint32 vertexCapacity );
        /**
         * @brief 자리를 받은 메시 하나를 제 구간에 채울 일을 쌓습니다 — 렌더 프록시가 있으면 GPU 복사(인덱스 · 위치 · 속성), 없으면 CPU 사본을 스테이징으로 올린다. 동적 메시는 인덱스만 채운다.
         * @return 채울 원본이 없으면(프록시도 CPU 정점도 없다) 오류를 남기고 `Rejected`, 스테이징 갱신의 결과면 그 결과입니다.
         */
        [[nodiscard]] RHISubmitResult queueMeshFill( IRHIDevice& device, const Entry& entry );
        /** @brief `queueMeshFill` 의 인덱스 구간입니다. */
        [[nodiscard]] RHISubmitResult queueIndexFill( IRHIDevice& device, const Entry& entry );
        /** @brief 이번 update 에서 받은 자리를 곧바로 돌려주고 다음 update 에 다시 채우게 합니다(갱신이 `Busy` 였다). */
        void abandonPlacement( Entry& inoutEntry );
        /** @brief 동적 메시의 구간에 지금 풀 버퍼로 올린 벌이 있는지입니다. 없으면 구간의 내용이 정해지지 않았다. */
        bool hasUploadedVertices( const Entry& entry ) const { return entry._payload._pUploaded != nullptr && entry._payload._uploadedBuffer == _vertexBuffer._buffer; }

    private:
        SpanPool          _spans; ///< 메시 내용 토큰 → 정점 · 인덱스 구간(집합 비교 · 펜스 지연 반납 · 다시 꾸릴 용량)
        RHIGeometryBuffer _vertexBuffer;
        IndexStream       _arrIndexStream[kIndexStreamCount]; ///< 그릴 인덱스 · 깊이 전용 인덱스(메시마다의 구간이 같다)
        /// @brief `repack` 안에서만 사는 옛 풀의 메시 → 자리입니다. 호출마다 비우고 칸은 다시 쓴다(맵의 메시는 모두 그 update 에서 본 것이라 살아 있다).
        unordered_map<const Mesh*, Placement> _mapScratchOldPlacement;
        /// @brief 올릴 정점 · 인덱스와 조각입니다. 프레임마다 할당하지 않습니다.
        vector<uint8>               _listScratchByte;  ///< 올릴 정점 — GPU 스트림 모양([위치 구간][속성 구간])
        vector<uint16>              _listScratchIndex; ///< 올릴 인덱스(프록시가 없는 메시)
        vector<RHIBufferCopyRegion> _listScratchDynamicRegion;
        vector<DynamicFillChunk>    _listScratchDynamicChunk;
        PROPERTY( NoSave )
        vector<GPUPendingCopy>    _listPendingCopy;   ///< 다음 프레임 업로드 단계가 기록할 정점 버퍼 복사(쌓인 순서)
        vector<RHIGeometryBuffer> _listRetiredBuffer; ///< 다시 꾸려 비운 옛 풀 정점 · 인덱스 버퍼 — 그것을 읽는 복사를 기록한 뒤 지연 해제한다
        MeshVertexFormat          _format;
        RHIBusyRetry              _uploadRetry; ///< 갱신이 `Busy` 라 자리를 놓은 메시가 있으면 다음 update 가 집합이 같아도 다시 채운다
        PROPERTY( NoSave )
        uint32 _liveVertexCount;
    };
} // namespace sw
