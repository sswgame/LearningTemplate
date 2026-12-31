/**
 * @file GPUMeshBatchBinding.h
 * @brief 배치 하나의 렌더 스레드 쪽 GPU 값(정점 · 인덱스 버퍼 · 풀 시작 · 변형 풀 시작 · 머티리얼 버퍼 · CB · 텍스처 슬롯)입니다.
 * @details 예전에는 이 칸들이 게임 스레드 배치(`GPUMeshBatch`) 안에 있어 렌더 스레드가 받은 사본에 덧썼다 — 그래서 배치 목록을 공유하지 못하고
 *          패킷마다 통째로 베꼈다(배치마다 shared_ptr 원자 연산). 이제 배치 목록은 불변 공유 값(`GPUSceneSnapshot`)이고, 렌더 스레드가 쓰는 칸은
 *          `GPUScene` 이 배치와 같은 번호로 따로 든다. 게임 스레드는 이 형식을 보지 않는다 — 렌더 쪽 값을 게임 쪽이 덮을 길이 형식으로 없다.
 *          언리얼은 `FMeshBatch`(게임 쪽 서술)와 `FMeshDrawCommand`(렌더 쪽 바인딩)를 나눈다(기억에 의존).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Scene/GPUSpanPool.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 연속한 두 배치가 멀티 드로우 한 번으로 묶이지 못한 까닭입니다(`None` 은 묶였다). */
    ENUM()
    enum class DrawGroupBreak : uint8
    {
        None,              ///< 묶인다
        NoMultiDraw,       ///< 백엔드에 멀티 드로우가 없거나 껐다
        Excluded,          ///< 다음 배치를 이 패스 · 뷰가 그리지 않는다(머티리얼 · 그림자 · 강조 거르기, 기하 없음)
        NotContiguous,     ///< 그리는 순서의 다음 배치가 간접 인자의 이웃이 아니다(깊이 정렬한 투명)
        Particle,          ///< 투명 큐의 입자가 사이에 낀다
        Pipeline,          ///< PSO(셰이더 퍼뮤테이션 · 렌더 상태)가 다르다
        VertexBuffer,      ///< 정점 풀 밖 메시라 정점 · 인덱스 버퍼가 다르다
        MaterialBuffer,    ///< 머티리얼 원소 버퍼(셰이더 타입)가 다르다
        MaterialConstants, ///< 머티리얼 상수 버퍼가 다르다(CB 를 거는 셰이더)
        MaterialTextures,  ///< 슬롯 바인딩 백엔드의 머티리얼 텍스처 칸이 다르다
        Meshlet,           ///< meshlet 간접 인자로 따로 그린다(`GPUMeshletCulling`)
        Count,
    };

    /**
     * @struct GPUMeshBatchBinding
     * @brief 배치 하나의 렌더 쪽 값입니다. `GPUScene` 이 스냅샷을 받을 때마다 기본값으로 다시 깔고 upload 가 채운다(예전 사본과 같은 수명).
     */
    struct GPUMeshBatchBinding
    {
        /**
         * @struct EmulatedMaterialTextureSlots
         * @brief 에뮬 bindless 백엔드(DX11 · GL · WebGPU)가 배치마다 t16..t31 에 거는 머티리얼 텍스처 SRV(서수 순서)입니다. 네이티브 bindless 백엔드에서는 늘 빈 값입니다.
         * @details 네이티브(DX12 · Vulkan)는 텍스처 번호를 머티리얼 원소 바이트(g_SwMaterials)에서 읽으므로 이 칸을 채우지 않는다. 그래서 병합 키에서 비교해도
         *          빈 값끼리라 늘 같고, 텍스처만 다른 배치가 멀티 드로우 하나로 묶인다(언리얼 bindless 머티리얼이 텍스처를 드로우 키에서 빼는 자리).
         *          모든 칸을 생성자가 빈 값으로 채운다. 0 은 유효한 SRV 번호라 빈 칸이 0 이면 다른 텍스처를 건다.
         */
        struct EmulatedMaterialTextureSlots
        {
            RHITextureSRVIndex _arrSRV[shaderslot::kMaterialTextureCount];

            EmulatedMaterialTextureSlots()
                : _arrSRV{}
            {
                for ( RHITextureSRVIndex& srv : _arrSRV )
                {
                    srv = kInvalidDescriptorIndex;
                }
            }

            /** @brief 머티리얼 사본의 SRV @p arrSRV 를 백엔드에 맞게 담은 칸입니다. 네이티브 bindless(@p bNativeBindless)면 빈 칸입니다. */
            static EmulatedMaterialTextureSlots make( const RHITextureSRVIndex ( &arrSRV )[shaderslot::kMaterialTextureCount], bool bNativeBindless )
            {
                EmulatedMaterialTextureSlots slots{};
                if ( bNativeBindless )
                    return slots;
                for ( uint32 slot = 0; slot < shaderslot::kMaterialTextureCount; ++slot )
                {
                    slots._arrSRV[slot] = arrSRV[slot];
                }
                return slots;
            }

            bool operator==( const EmulatedMaterialTextureSlots& other ) const
            {
                for ( uint32 slot = 0; slot < shaderslot::kMaterialTextureCount; ++slot )
                {
                    if ( _arrSRV[slot] != other._arrSRV[slot] )
                        return false;
                }
                return true;
            }
            bool operator!=( const EmulatedMaterialTextureSlots& other ) const { return ( *this == other ) == false; }
        };

        RHIBufferHandle _vertexBuffer{ 0 };    ///< [위치 구간][속성 구간] 정점 버퍼(RHIMeshVertexStreams) — 형식은 배치 메시의 `getVertexFormat()`
        uint32          _attributeOffset{ 0 }; ///< `_vertexBuffer` 에서 속성 구간이 시작하는 바이트(슬롯 2 를 여기서 건다)
        RHIBufferHandle _indexBuffer{ 0 };
        /// @brief 위치만 쓰는 깊이 패스가 `_indexBuffer` 대신 거는 인덱스 버퍼입니다(폭 · 자리가 같아 간접 인자를 함께 쓴다). 풀 밖 메시는 `_indexBuffer` 와 같은 버퍼다.
        RHIBufferHandle _depthIndexBuffer{ 0 };
        uint32          _indexStride{ sizeof( uint32 ) }; ///< 인덱스 한 칸의 바이트(풀은 2, 풀 밖 메시는 `MeshRenderData::getIndexStride`)
        /**
         * @brief 정점 풀 안에서 이 메시의 시작 위치(정점 단위)입니다. 간접 인자의 baseVertex 가 됩니다. 풀 밖의 메시는 0 이며 자기 정점 · 인덱스 버퍼를 씁니다.
         * @details upload() 에서 채운다. 같은 풀 버퍼를 쓰는 배치들은 정점 · 인덱스 버퍼를 다시 바인딩하지 않고 멀티 드로우로 묶인다.
         */
        uint32 _baseVertex{ 0 };
        /// @brief 인덱스 버퍼 안에서 이 배치의 첫 인덱스입니다(풀이면 메시의 인덱스 풀 시작 + 구간 첫 인덱스). 간접 인자의 startIndex 가 됩니다.
        uint32 _firstIndex{ 0 };
        /** @brief 모프 풀에서 이 배치 메시의 시작 오프셋(정점 단위)입니다. `kInvalidPoolBase` 면 모프를 하지 않습니다(`GPUScene::assignMorphBases`). 배치 표 `GPUBatchInfo` 에 실린다. */
        uint32 _morphVertexBase{ kInvalidPoolBase };
        /** @brief 정점 애니메이션(VAT) 테이블에서 이 배치 메시의 첫 원소입니다. `kInvalidPoolBase` 면 VAT 가 없습니다(`GPUScene::assignVertexAnimationBases`). */
        uint32 _vertexAnimationBase{ kInvalidPoolBase };
        /** @brief 이 배치를 맡은 meshlet 컬링 일의 번호입니다(`GPUMeshletCulling::getJobs`). `InvalidIndex` 면 배치 단위 간접 인자로 그립니다. */
        uint32 _meshletJob{ constant::InvalidIndex::kUint32 };
        /**
         * @brief 변형(모프 · 스킨 · VAT)이 필요한 메시인데 풀이 받지 못했습니다(상한 초과 · 버퍼 생성 실패). 이 배치는 그리지 않습니다.
         * @details 바인드 · 레스트 포즈로 대신 그리지 않는다 — 풀이 이유를 오류로 남겼다(`FrameGraphExecutor::shouldDrawBatchInPass` 가 거른다).
         */
        uint8 _bDeformRefused{ SW_FALSE };
        /** @brief 배치 머리 원소(`GPUMeshBatch::_materialIndex`)의 머티리얼 상수 버퍼 bindless 인덱스입니다(`MaterialRenderProxy::sync`). 원소 배열(g_SwMaterials)을 읽는 셰이더면 무효입니다. */
        RHIBufferSRVIndex _materialCb = kInvalidDescriptorIndex;
        /** @brief 그룹의 GPU 구조 버퍼(g_SwMaterials, t5)와 SRV 인덱스입니다. 인스턴스의 _materialIndex 가 이 버퍼의 원소를 고른다. */
        RHIBufferHandle   _materialBuffer{ 0 };
        RHIBufferSRVIndex _materialSRV = kInvalidDescriptorIndex;
        /** @brief 그룹 버퍼의 원소 수입니다. 드로우 루트 상수 g_SwMaterialCount 로 넘겨 셰이더가 인덱스를 클램프하게 합니다. */
        uint32 _materialCount{ 0 };
        /** @brief 배치 머리 원소의 머티리얼 텍스처 칸입니다. 에뮬 bindless 백엔드만 채운다(`EmulatedMaterialTextureSlots`). */
        EmulatedMaterialTextureSlots _emulatedMaterialTextures{};

        /** @brief 정점 · 인덱스 버퍼가 있어 그릴 수 있으면 true 입니다(둘은 짝이다 — 풀의 둘, 아니면 메시의 둘). */
        bool hasGeometry() const { return _vertexBuffer != nullptr && _indexBuffer != nullptr; }
        /** @brief 건 정점 · 인덱스 버퍼와 그 안의 시작 위치를 비웁니다. 다음 upload 가 다시 정합니다. */
        void clearGeometry()
        {
            _vertexBuffer     = nullptr;
            _indexBuffer      = nullptr;
            _depthIndexBuffer = nullptr;
            _baseVertex       = 0;
            _firstIndex       = 0;
        }

        /**
         * @brief 머티리얼 원소 버퍼(g_SwMaterials)를 선언한 셰이더(@p bShaderReadsMaterials)로 이 배치를 그릴 수 있으면 true 입니다. 그 셰이더는 그룹 버퍼가 있어야 그린다.
         * @details 머티리얼이 없거나 그룹 버퍼를 못 지은 배치(레이아웃 오류 · 버퍼 생성 실패 — 원인은 그 자리가 오류로 남겼다)는 그리지 않는다. 빈 슬롯은 Vulkan 에서 정의되지 않고,
         *          리플렉션으로 지은 대신 원소는 어느 칸이 텍스처인지 몰라 0(첫 실제 텍스처)을 읽힌다. 언리얼도 머티리얼 없는 메시를 대신 원소로 그리지 않고 기본 머티리얼(에셋)로 그린다.
         */
        bool canDrawWithMaterialSlot( bool bShaderReadsMaterials ) const { return bShaderReadsMaterials == false || hasMaterialBuffer(); }
        /** @brief 그룹 머티리얼 버퍼와 그 SRV 가 걸려 있으면 true 입니다. */
        bool hasMaterialBuffer() const { return _materialBuffer != nullptr && _materialSRV != kInvalidDescriptorIndex; }

        /**
         * @brief 두 배치가 머티리얼 쪽에서 멀티 드로우 하나로 묶이지 못하는 까닭입니다(묶이면 `None`). 버퍼, SRV, 원소 수, 에뮬 텍스처 칸이 같아야 하고, 머티리얼 CB 는
         *        셰이더가 그 슬롯을 바인딩할 때만(@p bShaderBindsMaterialCb) 비교합니다. 네이티브 bindless 백엔드의 텍스처 칸은 비어 있어 키를 가르지 않는다.
         * @details GPUScene 경로의 셰이더는 머티리얼을 구조 버퍼(`g_SwMaterials`, t5)에서 인스턴스의 `_materialIndex` 로 읽으므로 CB 슬롯이 없다.
         *          그런 셰이더에서 `_materialCb` 를 키에 넣으면 깊이순으로 섞인 투명 배치들이 이미지에 영향이 없는 값 때문에 하나씩 따로 그려진다
         *          (큐브 8000개와 도형 8종 씬에서 배치 1795개가 드로우 1206회였고, 이 값을 빼면 3회이면서 화면은 같다).
         */
        static DrawGroupBreak findMaterialBindingBreak( const GPUMeshBatchBinding& head, const GPUMeshBatchBinding& other, bool bShaderBindsMaterialCb )
        {
            const bool bDifferentMaterialBinding = other._materialBuffer != head._materialBuffer || other._materialSRV != head._materialSRV || other._materialCount != head._materialCount;
            if ( bDifferentMaterialBinding )
                return DrawGroupBreak::MaterialBuffer;
            if ( bShaderBindsMaterialCb && other._materialCb != head._materialCb )
                return DrawGroupBreak::MaterialConstants;
            return other._emulatedMaterialTextures == head._emulatedMaterialTextures ? DrawGroupBreak::None : DrawGroupBreak::MaterialTextures;
        }
    };
} // namespace sw
