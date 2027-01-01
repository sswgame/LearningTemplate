/**
 * @file MeshRenderData.h
 * @brief 메시 한 벌의 GPU 정점 · 인덱스 버퍼(렌더 쪽 프록시)입니다. 렌더러 · 업로드 큐만 include 한다 — 게임이 보는 `Mesh.h` 는 CPU 데이터만 든다.
 * @details 언리얼 `UStaticMesh` ↔ `FStaticMeshRenderData` 와 같은 갈림이다. 수명은 메시에 묶인다 — 메시가 만들 때 함께 만들고 소멸할 때 함께 놓으며,
 *          정점 · 스킨 · 모프가 바뀌면(`Mesh::setGeometry` · `setLODs` · `setSkin` · `setMorphTargets`) 메시가 `releaseBuffers` 로 버퍼를 놓아 다음 `initRHI` 가 새 내용을 올린다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/Mesh/MeshletSet.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIRenderResource.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class IRHIDevice;

    class Mesh;
    struct MeshDynamicVertices;

    /**
     * @class MeshRenderData
     * @brief `Mesh` 의 GPU 버퍼입니다. `Mesh::getRenderData` 로 얻는다. 디바이스 수명 통보(`RHIRenderResource`)를 받는다.
     */
    class SW_API MeshRenderData final : public RHIRenderResource
    {
    public:
        /** @brief `updateDynamicRHI` 의 결과입니다. */
        ENUM()
        enum class DynamicUpload : uint8
        {
            NoBuffer, ///< 버퍼가 없거나 동적 벌을 한 번도 올리지 못했다(`Busy`)
            Kept,     ///< 올라가 있던 벌 그대로다
            Uploaded, ///< 새 벌을 올렸다
        };

        /** @brief 메시가 만들 때 부릅니다. @p owner 는 이 객체보다 오래 산다(메시가 소유한다). */
        explicit MeshRenderData( Mesh& owner ) noexcept
            : _owner{ owner }
        {
        }
        /**
         * @brief 정점 버퍼를 해제합니다. 디바이스가 살아 있으면 반환하고, 이미 없으면 핸들만 버립니다.
         * @note 디바이스가 먼저 죽었다면 통보(`releaseRHI`, `clearRHI`)가 먼저 와서 핸들을 비워 두므로,
         *       소멸 순서와 상관없이 죽은 디바이스로 destroy 하지 않습니다.
         */
        ~MeshRenderData() override;

        /** @brief (RHIRenderResource) 살아 있는 디바이스에 정점 버퍼를 반환합니다. */
        void releaseRHI( IRHIDevice* pDevice ) override;
        /** @brief (RHIRenderResource) 디바이스가 이미 없을 때 부릅니다. 핸들만 버립니다. */
        void clearRHI( IRHIDevice* pDevice ) override;
        /**
         * @brief 메시의 CPU 정점을 디바이스에 업로드(또는 재업로드)합니다. 같은 디바이스면 여러 번 불러도 결과가 같습니다.
         * @details 올린 뒤 `MeshCPUAccess::ReleaseAfterUpload` 메시의 CPU 정점을 놓는다. 놓은 뒤 다시 올려야 하면(장치 교체) 원본 파일을 다시 읽는다.
         *          스킨 메시는 스키닝 원본(`getSkinRestBuffer` · `getSkinWeightBuffer`)도 여기서 한 번 올린다.
         */
        [[nodiscard]] bool initRHI( IRHIDevice* pDevice ) override;
        /**
         * @brief 동적 메시의 벌을 자기 정점 버퍼에 덮어 올립니다(정점 풀 밖). 버퍼가 없으면 먼저 만듭니다. 렌더 스레드만 부릅니다.
         * @details 같은 벌이면 올리지 않는다. `Busy` 면 앞 벌로 그리고(한 번도 못 올렸으면 그리지 않는다) 다음 프레임에 다시 올린다.
         * @return `NoBuffer` 면 그리지 않고, `Uploaded` 면 그릴 벌이 바뀐 것이다(배치 경계를 다시 올린다).
         */
        [[nodiscard]] DynamicUpload updateDynamicRHI( IRHIDevice* pDevice, const shared_ptr<const MeshDynamicVertices>& pVertices );
        /** @brief (RHIRenderResource) 장치 교체의 워커 준비 — 버퍼가 없고 CPU 정점을 놓은 메시의 원본 파일을 다시 읽습니다. */
        void prepareRHI() override;

        /** @brief 버퍼를 모두 실제로 해제합니다. 살아 있는 디바이스면 반환하고, 아니면 버립니다. 메시 내용이 바뀔 때 메시가 부릅니다. */
        void releaseBuffers();

        /** @brief GPU 정점 버퍼 핸들을 반환합니다(그릴 정점 흐름 — LOD 0 뒤에 낮은 단계). */
        RHIBufferHandle getVertexBuffer() const { return _vertex._buffer; }
        /** @brief GPU 인덱스 버퍼 핸들을 반환합니다(그릴 인덱스 흐름 — LOD 0 뒤에 낮은 단계, 값은 정점 흐름 번호). 한 칸의 바이트는 `getIndexStride` 다. */
        RHIBufferHandle getIndexBuffer() const { return _index._buffer; }
        /** @brief 올린 인덱스 버퍼 한 칸의 바이트입니다(그릴 정점이 65536 개 이하면 2, 아니면 4 — `MeshAssetFormat::getIndexBytes`). 거는 쪽은 이 값으로 건다. */
        uint32 getIndexStride() const { return _indexStride; }
        /**
         * @brief 인덱스 버퍼 안에서 깊이 전용 인덱스 흐름이 시작하는 바이트입니다. uint16 으로 올린 메시만 갖는다(uint32 메시는 0 — 정점 풀에 들지 않아 읽는 곳이 없다).
         * @details 위치 결과가 같은 정점을 첫 정점 하나로 바꾸고 삼각형을 정점 캐시 순서로 다시 놓은 것이다. 길이와 구간 · LOD 의 범위는 그릴 인덱스 흐름과 같아 간접 인자를 그대로 쓴다.
         *          노멀 · UV 이음매에서 갈린 정점을 깊이 · 그림자 패스가 여러 번 변환하지 않게 한다(언리얼 `r.UseDepthOnlyIndexBuffer` 자리).
         */
        uint32 getDepthIndexOffset() const { return _depthIndexOffset; }
        /** @brief @p mesh 의 그릴 인덱스 흐름을 uint16 으로 옮겨 @p pDestination(`Mesh::getDrawIndexCount` 칸)에 씁니다. 그릴 정점이 65536 개 이하인 메시만 받습니다. */
        static void writeShortIndices( const Mesh& mesh, uint16* pDestination );
        /**
         * @brief 스킨 메시의 레스트 버퍼 핸들입니다. 배치는 [그릴 정점의 레스트][역 바인드(본마다 하나)][모프 차이] 이고 원소는 `GPUMorphVertex`(float4 셋) 다. 스킨이 없으면 무효입니다.
         * @details 스키닝 풀(`GPUSkinSourcePool`)이 제 구간으로 GPU 복사하는 원본이다. 차이는 정점별로 모여 있고 정점 안에서는 타깃 번호 · 차이 번호 차례이며 위치 w 가 타깃 번호다.
         */
        RHIBufferHandle getSkinRestBuffer() const { return _skinRest._buffer; }
        /** @brief 스킨 메시의 가중치 버퍼 핸들입니다. 그릴 정점마다 float4 셋(가중치 · 본 번호 · 이 메시의 차이 안 시작과 수)입니다. 스킨이 없으면 무효입니다. */
        RHIBufferHandle getSkinWeightBuffer() const { return _skinWeight._buffer; }
        /** @brief 올린 메시의 meshlet 입니다. 대상이 아니면(`MeshletSet::isEligible`) 비어 있습니다. */
        const MeshletSet& getMeshlets() const { return _meshlets; }
        /**
         * @brief 살아 있는 디바이스에 올라가 있는지 반환합니다.
         * @details 옛 디바이스가 죽으면 통보(`RHIRenderResource`)가 먼저 와서 핸들을 비운다. 그래서 값이 남아
         *          있다는 것만으로 "살아 있는 디바이스의 것" 임이 보장된다(업로드 큐는 백엔드 교체 뒤 다시 올릴 메시를 이 값으로 고른다).
         */
        bool isRHIValid() const { return _vertex.isResident() && _index.isResident(); }

    private:
        /**
         * @struct DeviceBuffer
         * @brief 만들어 준 디바이스를 함께 보관하는 GPU 버퍼 핸들입니다. 디바이스가 죽기 전에 통보가 와서 비워지므로, 값이 남아 있으면 유효합니다. 복사하지 않습니다(두 번 놓는다).
         */
        struct DeviceBuffer
        {
            RHIBufferHandle _buffer{ 0 };        ///< 0 이면 초기화된 적이 없거나 잊은 상태입니다
            IRHIDevice*     _pDevice{ nullptr }; ///< 만들어 준 디바이스. 통보를 받으므로 죽은 뒤에 남아 있지 않습니다

            DeviceBuffer()                                 = default;
            DeviceBuffer( const DeviceBuffer& )            = delete;
            DeviceBuffer& operator=( const DeviceBuffer& ) = delete;

            /** @brief 초기화되어 있으면 true 입니다. 디바이스가 죽으면 통보(`RHIRenderResource`)가 먼저 와서 여기를 비웁니다. */
            bool isResident() const { return _buffer != nullptr; }
            /** @brief 방금 만든 핸들을 만들어 준 디바이스와 함께 보관합니다. */
            void attach( IRHIDevice* pDevice, RHIBufferHandle buffer )
            {
                _pDevice = pDevice;
                _buffer  = buffer;
            }
            /** @brief 핸들을 잊습니다. 죽은 디바이스의 것을 destroy 하면 해제 후 사용이므로, 잊는 것이 옳을 때 씁니다. */
            void clear() { attach( nullptr, RHIBufferHandle{ 0 } ); }
            /** @brief 살아 있는 디바이스면 핸들을 반환하고(`IRHIDevice::releaseHandle`), 아니면 버린 뒤 비웁니다. */
            void release();

        private:
            /** @brief 이 버퍼를 만들어 준 디바이스입니다. 통보 덕에 여기 남아 있다면 아직 살아 있습니다. */
            IRHIDevice* getLiveDevice() const { return isResident() ? _pDevice : nullptr; }
        };

        /** @brief 스킨 메시의 레스트 · 가중치 버퍼를 만듭니다. 못 만들면 오류를 남기고 둘 다 놓은 뒤 false 입니다. */
        [[nodiscard]] bool createSkinBuffers( IRHIDevice* pDevice );

    private:
        Mesh& _owner;
        /** @brief 정점 · 인덱스 버퍼와 스킨 메시의 레스트 · 가중치 버퍼입니다. 어느 디바이스의 것인지를 함께 가지고 있습니다(DeviceBuffer). 함께 만들고 함께 놓는다. */
        DeviceBuffer _vertex;
        DeviceBuffer _index;
        DeviceBuffer _skinRest;
        DeviceBuffer _skinWeight;
        uint32       _indexStride{ sizeof( uint32 ) }; ///< 올릴 때 정한 인덱스 폭(바이트)
        uint32       _depthIndexOffset{ 0 };           ///< `_index` 안 깊이 전용 인덱스 흐름의 시작(바이트)
        /// @brief `_vertex` 에 올라간 동적 벌입니다(`updateDynamicRHI`). 버퍼를 놓으면 비웁니다.
        shared_ptr<const MeshDynamicVertices> _pUploadedDynamic;
        MeshletSet                            _meshlets; ///< 버퍼와 함께 만들고 함께 비운다(CPU 정점을 놓기 전에 만든다)
    };
} // namespace sw
