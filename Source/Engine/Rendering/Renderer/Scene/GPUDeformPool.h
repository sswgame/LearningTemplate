/**
 * @file GPUDeformPool.h
 * @brief GPU 가 변형한 정점을 담는 풀입니다. 언리얼의 GPU Skin Cache 에 해당합니다.
 *
 * [무엇을 푸는가]
 * CPU 에서 정점을 실시간으로 바꾸면 매 프레임 다시 올려야 한다. 그런데 `Mesh::setVertices`
 * 는 정점 버퍼를 파괴하고 다시 만든다. 메시마다, 프레임마다 그렇다. 게다가 그 호출은 게임 스레드라
 * OpenGL 에서는 컨텍스트가 없다(`_bThreadSafeResourceCreation == false`). 그래서 GPU 가 한다.
 *
 * [왜 메시마다 버퍼가 아니라 풀인가]
 * 이 엔진의 규약은 "드로우 사이에 바인딩이 바뀌지 않는다" 이다. 인스턴스, 머티리얼, 가시 목록이 모두
 * 큰 버퍼 하나이고 드로우는 인덱스로 읽는다. 메시마다 버퍼를 두면 드로우마다 SRV 를 교체해야
 * 해서 그 규약이 깨진다. 풀 하나에 구간을 나눠 주면 SRV 는 패스당 한 번 바인딩하고, 배치는 시작
 * 오프셋만 배치 테이블(`g_SwBatches`, t9)에 싣는다. 언리얼 스킨 캐시도 캐시 버퍼를 할당해 섹션마다 나눠 쓴다.
 *
 * [왜 정점 버퍼가 아니라 구조화 버퍼인가]
 * 언리얼은 결과를 정점 스트림으로 연결하고(`FGPUSkinPassthroughVertexFactory`), 유니티는 정점 버퍼를
 * `Raw` 로 열어 컴퓨트가 직접 쓴다. 둘 다 "정점 버퍼이면서 UAV" 를 요구하는데 이 엔진에서는 그것이 가장
 * 비싼 방법이다. `createBuffer` 는 `Vertex` 플래그를 보면 `UnorderedAccess` 를 버리고, DX12 의
 * `createBuffer(Vertex)` 는 UPLOAD 힙이라 UAV 가 될 수 없으며, DX11 은 구조화 버퍼와 정점 버퍼를 겸할 수
 * 없다. 그래서 결과를 구조화 버퍼에 두고 정점 셰이더가 `SV_VertexID` 로 읽는다(정점 풀링).
 * 이미 네 백엔드에서 도는 `RHIStructuredBuffer` 을 그대로 쓰므로 백엔드 분기가 없다.
 *
 * [스키닝]
 * 결과 버퍼는 두 구간이다. [모프 메시][스킨 인스턴스] 순서이며, 모프 컴퓨트(mesh_morph.hlsl)는 앞 구간을, 스키닝 컴퓨트(mesh_skin.hlsl)는 뒤 구간을
 * 쓴다. 스킨 데이터는 원본(`Mesh::getContentID` 가 같은 메시들)마다 한 번만 올라간다. 레스트 정점(`GPUSkinSourcePool::_restBuffer`)과 정점마다 가중치와
 * 본 번호(`GPUSkinSourcePool::_weightBuffer`, float4 둘)가 그것이다. 스킨 인스턴스(그리는 메시 객체이며 캐릭터, 군중 묶음, 사본이 해당한다)는 결과 구간, 원본 구간, 정점 수,
 * 팔레트 시작을 인스턴스 테이블(`GPUSkinInstanceTable::_rowBuffer`, uint4 셋)에 한 줄씩 가지고, 포즈(`GPUSkinInstanceTable::_poseBuffer`, 본 하나가 float4 셋인 모델 공간 행렬)는 프레임마다 올라간다.
 * 역 바인드를 곱한 팔레트(`GPUSkinInstanceTable::_paletteBuffer`)는 스키닝 바로 앞의 컴퓨트(skin_palette.hlsl)가 짓는다 — 역 바인드는 원본마다 한 벌이라 레스트 버퍼에 함께 있다.
 * 컴퓨트는 디스패치 하나로 스킨 구간 전체를 돌며 정점마다 인스턴스를 묶음 → 인스턴스 표(`GPUSkinInstanceRow::populateInstanceBuffer`)로 찾는다. 그래서 같은 캐릭터의 사본이 여럿이어도 레스트와
 * 가중치는 한 벌이고, 인스턴스가 늘거나 줄어도 다시 올리는 것은 인스턴스 테이블뿐이다(언리얼 스킨 캐시가 같은 스켈레탈 메시의 정점 데이터를 나누는
 * 것과 같은 방식이다). 결과를 읽는 쪽(정점 셰이더)은 모프와 똑같아 새 그리기 코드가 없다.
 *
 * [모프 구간의 부분 갱신]
 * 모프 메시는 정점 풀(`GPUMeshVertexPool`)과 같은 구간 풀(`GPUSpanPool`)을 쓴다. 메시마다 구간과 칸 번호를 받고, 집합이 바뀌면 들어온 메시의 레스트만
 * 그 구간에 올린다(`updateBufferRegions`, `Busy` 면 다음 `update` 가 처음부터 다시 꾸린다). 나간 메시의 구간은 그 `update` 의 펜스 값(`GPUFrameFence`)을 GPU 가 끝낸 뒤에 돌려받는다. 칸 번호(레스트 노멀의 w)는
 * 메시가 풀에 있는 동안 바뀌지 않는다. 모프 구간의 길이는 용량이라 빈 자리가 섞인다 — 컴퓨트는 빈 자리도 돌지만 아무도 그 결과를 읽지 않는다.
 * 스킨 구간은 모프 용량 뒤에서 시작하므로 모프 메시가 들고 나도 용량이 그대로면 스킨 인스턴스의 시작이 바뀌지 않는다.
 *
 * [동적 메시(천)의 노멀 · 탄젠트]
 * GPU 모프를 켠 동적 메시는 모프 구간에 들고, 새 벌이 온 프레임에 시뮬레이션이 낸 원천 위치만 위치 버퍼의 제 구간에 올린다(`uploadDynamicVertices` — 정점마다가 아니라 격자 점마다 16 B 다).
 * 모프 컴퓨트가 그것을 메시 공간의 정점으로 편다. 레스트(UV · 칸 번호)는 첫 기하의 것이고, 정점이 통째로 온 벌(`Mesh::setDynamicVertices`)만 레스트도 덮는다. 프로그램 자리에는 정점마다의 이웃 삼각형 표를
 * 싣고(칸 표의 z = 1) 모프 컴퓨트가 위치에서 노멀 · 탄젠트를 다시 구한다 — 언리얼 GPU Skin Cache 의 "Recompute Tangents" 자리다. 정점을 묶지(용접) 않으므로 면이 정점을 나눠 쓰는 인덱스 메시라야 한다.
 *
 * [스킨 결과의 지난 프레임 — 화면 속도]
 * 스킨 구간은 두 벌이다(앞 벌 · 뒤 벌, 각각 `GPUSkinInstanceTable::getHalfCapacity`). 프레임마다 쓰는 벌을 바꾸고(`advanceSkinHistory`) 스키닝 컴퓨트는 이번 벌에 쓴다 — 다른 벌에는 지난 프레임의 결과가
 * 그대로 남아 정점 셰이더가 지난 위치로 읽는다(화면 속도). 언리얼 GPU Skin Cache 가 지난 위치 버퍼를 따로 두는 것과 같은 자리이고, 지난 팔레트로 한 번 더 스키닝하지 않는다.
 * 칸 표가 이번 시작과 지난 프레임의 시작을 함께 싣는다. 캐릭터 하나가 들고 나거나 LOD 가 바뀌어 배치를 다시 놓아도 다른 칸은 옛 자리에서 지난 위치를 찾고, 기록이 없는 것은
 * 새로 온 칸(번호 · 세대 · 메시 · 단계 가운데 하나라도 다르다)뿐이다. 언리얼은 섹션마다 할당을 붙들어 같은 결과를 얻는다. 여기서는 구간을 붙들지 않아 빈틈이 없고 디스패치가 실제 정점 수만큼만 돈다.
 * 모두의 기록이 사라지는 것은 벌이 통째로 옮겨질 때(벌 용량 · 모프 용량이 바뀜, 결과 버퍼를 새로 만듦)와 지난 프레임에 디스패치하지 않았을 때다(`getSkinPreviousShift`).
 *
 * [스킨 원본의 구간 갱신]
 * 스킨 원본도 같은 구조다. 원본(스킨 데이터 번호)마다 레스트 구간 · 역 바인드와 모프 차이 구간(둘 다 레스트 버퍼 `GPUSkinSourcePool::_restBuffer` 안, 원소 하나 = float4 셋)과 가중치 구간(`GPUSkinSourcePool::_weightBuffer`)을
 * 구간 풀(`GPUSpanPool`, 구간 셋 · 할당기 둘)에서 받고, 새로 들어온 원본의 구간만 채운다. 내용은 메시의 렌더 프록시(`MeshRenderData::getSkinRestBuffer` · `getSkinWeightBuffer`)가 만들 때 한 번 올렸고
 * 풀은 거기서 GPU 복사만 쌓는다(`recordPendingCopies`, 프레임 업로드 단계). 프록시는 메시를 읽거나 조립한 워커가 만들어 렌더 스레드는 CPU 정점을 읽지 않는다(언리얼이 `FSkeletalMeshRenderData` 의 버퍼를 로드 때 올리는 것과 같다).
 * 나간 원본의 구간은 펜스 값이 끝난 뒤에 돌려받는다. 다 차면 1.5 배로 다시 만들고, 있던 원본은 옛 버퍼에서 GPU 복사로 옮긴다.
 * 가중치 안의 차이 시작 번호는 원본의 첫 차이에 대한 상대 번호라 다른 원본이 들고 나도 바뀌지 않는다. 시작 넷(가중치 · 레스트 · 역 바인드 · 차이)은 인스턴스 표 줄이 싣는다.
 * 같은 원본을 쓰는 인스턴스는 한 구간을 나눠 쓰며 표시할 때 센다(`GPUSpanPool::Entry::_markCount`). 언리얼 GPU Skin Cache 가 스켈레탈 메시마다 버퍼 구간을 나누고, 유니티 GPU skinning 이 메시 단위 버퍼 구간을 두는 것과 같은 선이다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Identity/IDAllocator.h"
#include "Core/Identity/IdentityToken.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/PackedValues.h"
#include "Core/Memory/Memory.h"

#include "Engine/Animation/Scene/AnimationSkinAllocation.h"
#include "Engine/Rendering/Graphics/Core/RHIFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Scene/GPUSpanPool.h"

namespace sw
{
    struct GPUDynamicMesh;
    struct GPUSkinPalette;

    class IRHICommandList;
    class IRHIDevice;
    class RHIUploadPhase;
    struct MeshDynamicVertices;
    class Mesh;

    /**
     * @struct GPUDeformResult
     * @brief 변형 결과 정점 하나입니다(`g_SwMorphVertices` — uint 다섯, binding_slots.hlsli `SW_MORPH_RESULT_WORDS_PER_VERTEX`). 컴퓨트가 쓰고 정점 셰이더가 읽는다.
     * @details 노멀 · 탄젠트는 옥타헤드럴 snorm16 둘(셰이더 `Octahedral::pack` 과 같은 바이트), 탄젠트 부호는 레스트(입력 스트림) 값이라 싣지 않는다.
     *          float4 셋(48 B)에서 20 B 다 — 캐릭터 200 명의 결과 풀이 그만큼 준다. CPU 는 진단(`SkipDispatch`)에서만 채운다.
     */
    struct GPUDeformResult
    {
        float32          _arrPosition[3]{};
        OctahedralNormal _normal{};
        OctahedralNormal _tangent{};

        /** @brief 레스트 정점을 변형 없이 결과 배치로 담습니다. */
        [[nodiscard]] static GPUDeformResult fromVertex( const MeshVertex& vertex );
    };

    static_assert( sizeof( GPUMorphVertex ) == shaderslot::kMorphFloat4PerVertex * sizeof( float4 ), "모프 풀 정점은 SW_MORPH_FLOAT4_PER_VERTEX 개의 float4 여야 한다 — 셰이더가 [3i], [3i+1], [3i+2] 로 읽는다" );
    static_assert( sizeof( GPUDeformResult ) == shaderslot::kMorphResultWordsPerVertex * sizeof( uint32 ), "변형 결과는 SW_MORPH_RESULT_WORDS_PER_VERTEX 개의 uint 여야 한다 — 셰이더가 단어로 읽는다" );

    /**
     * @struct GPUSkinInstanceRow
     * @brief 스킨 인스턴스 테이블의 한 줄(uint4 셋)입니다. 셰이더 skin_palette.hlsl · mesh_skin.hlsl 이 `g_SkinInstances[3i]` 부터 셋으로 읽습니다.
     */
    struct SW_API GPUSkinInstanceRow
    {
        uint32 _resultOffset{ 0 };     ///< 스킨 구간 안에서 이 인스턴스의 결과 시작(정점)
        uint32 _sourceBase{ 0 };       ///< 원본 가중치 구간의 시작(가중치 버퍼의 정점)
        uint32 _vertexCount{ 0 };      ///< 정점 수
        uint32 _paletteBase{ 0 };      ///< 팔레트에서의 시작 본
        uint32 _frameValueBase{ 0 };   ///< 둘째 uint4. 팔레트 버퍼를 float 배열로 볼 때 이 인스턴스 프레임 값의 시작([0] 스키닝 방식, 뒤로 모프 가중치)
        uint32 _morphTargetCount{ 0 }; ///< 모프 타깃 수
        uint32 _restBase{ 0 };         ///< 원본 레스트 구간의 시작(레스트 버퍼의 정점)
        uint32 _deltaBase{ 0 };        ///< 원본 모프 차이의 시작(레스트 버퍼의 원소 — 가중치 안 차이 시작은 이 자리 기준 상대 번호)
        uint32 _inverseBindBase{ 0 };  ///< 셋째 uint4. 원본 역 바인드의 시작(레스트 버퍼의 원소, 본마다 하나 = 행렬의 0 · 1 · 2 열)
        uint32 _arrPadding[3]{};

        /**
         * @brief 스킨 인스턴스 버퍼(uint4 배열)에 올릴 낱말을 짓습니다. 앞은 줄 @p listRow, 뒤는 정점 `shaderslot::kSkinVerticesPerGroup` 개마다 낱말 하나인 묶음 → 인스턴스 표다.
         * @details 표의 값은 묶음 첫 정점이 속한 줄(결과 시작이 그 정점 이하인 마지막 줄)이고, 셰이더는 거기서 앞으로만 찾는다. 줄은 결과 시작 순이어야 한다.
         * @param skinVertexCount 스킨 구간의 정점 수입니다. 줄이 없으면 결과는 비어 있다.
         */
        static void populateInstanceBuffer( const vector<GPUSkinInstanceRow>& listRow, uint32 skinVertexCount, vector<uint32>& outListWord );
        /**
         * @brief 이 인스턴스의 본 행(모델 공간)과 프레임 값(스키닝 방식 · 모프 가중치)을 포즈 버퍼 @p pPose 의 제 자리에 모두 씁니다. 지난 값이 남는 자리는 없다.
         * @details 팔레트 항목이 없거나 본이 모자라면 그 본은 바인드 자세(곱한 팔레트가 단위 변환), 없는 모프 가중치는 0 이다. 인스턴스끼리 쓰는 자리가 겹치지 않아 병렬로 부를 수 있다.
         * @param listInverseBind 이 인스턴스 메시의 역 바인드입니다(길이가 본 수).
         * @param pEntry          이번 프레임 팔레트 항목입니다(아직 평가되지 않은 칸은 nullptr).
         */
        void writePose( float4* pPose, const vector<float4x4>& listInverseBind, const GPUSkinPalette* pEntry, const vector<float4>* pListRow, const vector<float32>* pListMorphWeight ) const;
    };

    static_assert( sizeof( GPUSkinInstanceRow ) == static_cast<size_t>( shaderslot::kSkinUint4PerInstance ) * 16, "스킨 인스턴스 줄은 uint4 셋이어야 한다(mesh_skin.hlsl)" );

    /**
     * @struct GPUSkinResultOffset
     * @brief 스킨 칸 표(`g_SwSkinResultOffsets`, uint4)의 한 칸입니다 — 결과 시작, 변형한 단계의 첫 정점(정점 흐름 번호), 지난 프레임의 결과 시작입니다. 정점 셰이더는 `시작 + (번호 - 첫 정점)` 을 읽는다.
     * @details 둘을 한 값(시작 - 첫 정점)으로 접지 않는다 — 부호 없는 뺄셈이 무효 값(`kInvalidPoolBase`)과 우연히 같아질 수 있다.
     */
    struct GPUSkinResultOffset
    {
        uint32 _resultStart{ constant::InvalidIndex::kUint32 };   ///< 모프 풀 안 결과의 첫 원소. 결과가 없는 칸은 무효다
        uint32 _firstVertex{ 0 };                                 ///< 변형한 단계의 첫 정점(LOD 0 · 모든 단계면 0)
        uint32 _previousStart{ constant::InvalidIndex::kUint32 }; ///< 지난 프레임의 `_resultStart`(앞 벌 기준). 같은 주인의 지난 결과가 없으면 무효다
        uint32 _padding{ 0 };                                     ///< 원소를 uint4 로 맞춘다
    };
    static_assert( sizeof( GPUSkinResultOffset ) == 16, "스킨 칸 표의 칸은 uint4 다(binding.hlsli g_SwSkinResultOffsets)" );

    /**
     * @class GPUMorphRestPool
     * @brief 모프 메시의 레스트 정점 구간과 변형 프로그램 표입니다(`GPUDeformPool` 의 앞 구간). 파일 머리말 "모프 구간의 부분 갱신" 참고.
     * @details 노멀을 GPU 가 구하는 동적 메시(천)의 원천 위치는 위치 버퍼에서 레스트와 같은 구간을 쓴다. 구간은 정점 수에 머리(`shaderslot::kDynamicPositionHeaderFloat4`)를 더한 크기라
     *          위치 수(정점 수의 약수)가 넘지 않는다. 메시마다의 구간이라 천 하나가 들고 나도 남은 천의 위치 · 이웃 표는 그대로 있다.
     */
    class GPUMorphRestPool
    {
    public:
        /**
         * @brief 모프 메시 집합을 맞춥니다. 들어온 메시의 레스트만 올립니다. @return 어느 모프 메시의 구간이라도 바뀌었으면 true 입니다.
         * @param bRepack 지난 갱신이 `Busy` 였다. 집합이 같아도 처음부터 다시 꾸린다.
         */
        [[nodiscard]] bool update( const RHIUploadPhase& phase, const vector<Mesh*>& listMorphMesh, uint32 maxVertexCount, bool bRepack, RHIBusyRetry& uploadRetry );
        /** @brief 변형 프로그램을 프로그램 버퍼에 맞춥니다(`GPUDeformPool::updateDeformPrograms`). */
        void updatePrograms( const RHIUploadPhase& phase );
        /** @brief 동적 메시의 새 벌을 올립니다(벌이 그대로면 아무것도 하지 않습니다). 노멀을 GPU 가 구하는 메시는 위치를 위치 버퍼에, 정점이 온 벌은 레스트 구간에도 덮는다. `updatePrograms` 뒤 프레임마다 부릅니다(위치 구간을 그쪽이 정한다). */
        void uploadDynamicRests( IRHIDevice& device, const vector<GPUDynamicMesh>& listDynamicMesh, RHIBusyRetry& uploadRetry );
        /**
         * @brief 인덱스 삼각형의 정점-삼각형 이웃 표를 @p inoutListElement 끝에 붙입니다(mesh_morph.hlsl 이 읽는 배치).
         * @details 앞 정점 수 칸은 (x = 표 시작에서 그 정점의 모서리까지 거리, y = 삼각형 수), 뒤는 모서리마다 (x, y = 그 정점 다음의 두 꼭짓점, 감김 순)이다.
         */
        static void appendNeighborTable( const vector<uint32>& listIndex, uint32 vertexCount, vector<float4>& inoutListElement );
        /** @brief 버퍼와 집합을 놓습니다. */
        void release( IRHIDevice* pDevice );

        /** @brief 메시의 구간 시작(정점)입니다. 구간을 받지 못했으면 `kInvalidPoolBase` 입니다. */
        [[nodiscard]] uint32 findBase( const Mesh& mesh ) const;
        /** @brief 모프 구간의 길이(용량, 빈 자리 포함)입니다. */
        [[nodiscard]] uint32 getCapacity() const { return _spans.getAllocator( 0 ).getCapacity(); }
        /** @brief 레스트 버퍼입니다. */
        const RHIStructuredBuffer& getRestBuffer() const { return _restBuffer; }
        /** @brief 변형 프로그램 버퍼입니다. */
        const RHIStructuredBuffer& getProgramBuffer() const { return _programBuffer; }
        /** @brief 동적 메시의 원천 위치 버퍼입니다(`GPUDeformPool::getDynamicPositionBuffer`). */
        const RHIStructuredBuffer& getDynamicPositionBuffer() const { return _dynamicPositionBuffer; }

    private:
        /** @brief 모프 구간 정책입니다. 메시 내용 토큰마다 레스트 구간 하나(정점 수)입니다. */
        struct SpanPolicy
        {
            using Key = IdentityToken;
            struct Payload
            {
                const Mesh* _pMesh{ nullptr };         ///< 이번 `update` 에서 본 메시(그 호출 동안만 따라간다 — 쓸기가 못 본 항목을 지운다)
                uint32      _slot{ kInvalidPoolBase }; ///< 칸 번호(`_listMesh` 의 자리). 레스트 노멀의 w 가 이 번호 + 1 이다
            };
            static constexpr uint32 kSpanCount      = 1u;
            static constexpr uint32 kAllocatorCount = 1u;
            static constexpr uint32 getAllocatorOf( uint32 ) { return 0u; }
        };
        using SpanPool = GPUSpanPool<SpanPolicy>;
        using Entry    = SpanPool::Entry;

        /// @brief 모프 구간의 최소 용량(정점 수)입니다. 미리보기 메시 하나가 들어올 때마다 다시 채우지 않게 합니다.
        static constexpr uint32 kMinVertices = 4u * 1024u;

        /** @brief 들어온 메시에 구간과 칸을 주고 레스트를 올립니다. @return 자리가 모자라면 false 입니다(호출자가 다시 채웁니다). */
        [[nodiscard]] bool placeAdded( IRHIDevice* pDevice, RHIBusyRetry& uploadRetry );
        /** @brief 모프 구간을 새 레스트 버퍼로 다시 채웁니다. 살아 있는 모프 메시를 앞에서부터 다시 잇습니다. */
        void repack( const RHIUploadPhase& phase, uint32 maxVertexCount, RHIBusyRetry& uploadRetry );
        /// @brief 레스트를 채울 정점 범위 [`_begin`, `_end`) 하나입니다. 구간끼리 쓰는 칸이 겹치지 않는다.
        struct FillChunk
        {
            const Mesh*               _pMesh{ nullptr };
            const vector<MeshVertex>* _pListVertex{ nullptr }; ///< 메시의 처음 정점, 또는 동적 메시의 이번 벌(스냅샷이 붙든다)
            uint32                    _slot{ 0 };
            uint32                    _restFirst{ 0 }; ///< 받는 메모리에서 이 메시의 레스트가 시작하는 원소
            uint32                    _begin{ 0 };
            uint32                    _end{ 0 };
        };
        /// @brief 위치 버퍼에 채울 동적 메시 하나입니다. 메시끼리 쓰는 칸이 겹치지 않는다.
        struct PositionFill
        {
            const MeshDynamicVertices* _pVertices{ nullptr }; ///< 이번 벌(스냅샷이 붙든다)
            uint32                     _first{ 0 };           ///< 받는 메모리에서 이 메시의 구간이 시작하는 원소
        };
        /// @brief 칸 하나의 프로그램 표 값을 정한 것입니다. 빈 칸은 기본값이다.
        struct ProgramSlot
        {
            IdentityToken _contentID{};
            uint64        _generation{ constant::InvalidIndex::kUint64 }; ///< `Mesh::getGPUDeformProgramGeneration`

            bool operator==( const ProgramSlot& other ) const { return _contentID == other._contentID && _generation == other._generation; }
        };
        /// @brief 올라가 있는 이웃 삼각형 표 하나입니다. 위상만의 값이라 인덱스 · 정점 수가 같은 천이 나눠 쓴다. 지은 메시가 먼저 사라질 수 있어 인덱스는 사본이다.
        struct NeighborTable
        {
            vector<uint32> _listIndex;
            uint32         _vertexCount{ 0 };
            float32        _start{ 0.0f }; ///< 프로그램 버퍼 안 시작 원소(칸 표에 float 로 싣는다)
        };
        /// @brief 칸 표에서 프로그램이 없는 메시의 시작 원소 값입니다(mesh_morph.hlsl).
        static constexpr float32 kNoProgram = -1.0f;
        /** @brief 메시가 구간에 받을 원소 수입니다. 노멀을 GPU 가 구하면 위치 버퍼의 머리 몫을 더한다. */
        [[nodiscard]] static uint32 getSpanCount( const Mesh& mesh );
        /** @brief 메시의 프로그램이 이미 버퍼에 있으면 그 시작 원소(없는 메시는 `kNoProgram`), 새로 올려야 하면 nullopt 입니다. */
        [[nodiscard]] optional<float32> findProgramStart( const Mesh* pMesh ) const;
        /** @brief 메시의 프로그램이나 이웃 표를 사본 끝에 붙입니다. @return 그 시작 원소입니다. */
        [[nodiscard]] float32 appendProgram( const Mesh& mesh );
        /** @brief 칸 표의 값 하나입니다(x = 프로그램 시작, y = 구간 시작 정점, z = 1 이면 이웃 표, w = 위치 구간 시작 원소). */
        [[nodiscard]] float4 makeSlotHead( const Mesh* pMesh, float32 programStart ) const;
        /** @brief 칸 표와 프로그램 · 이웃 표를 통째로 다시 짓고 위치 버퍼의 용량을 맞춥니다. */
        void rebuildPrograms( IRHIDevice* pDevice );
        /** @brief 메시 하나의 레스트(@p vertexCount 칸)를 받는 메모리의 @p restFirst 부터 채울 일을 정점 구간으로 잘라 쌓습니다. */
        void queueRests( const Mesh& mesh, const vector<MeshVertex>& listVertex, uint32 vertexCount, uint32 slot, uint32 restFirst );
        /** @brief 쌓인 구간을 병렬로 @p pRest 에 씁니다. */
        void fillRests( GPUMorphVertex* pRest );
        /** @brief 쌓인 구간을 `_listScratchRegion` 의 자리에 올립니다. 바이트는 워커가 업로드 메모리에 바로 쓴다(`IRHIDevice::fillBufferRegions`). */
        void flushRests( IRHIDevice& device, RHIBusyRetry& uploadRetry );

    private:
        RHIStructuredBuffer _restBuffer;
        RHIStructuredBuffer _programBuffer;
        RHIStructuredBuffer _dynamicPositionBuffer; ///< 노멀을 GPU 가 구하는 동적 메시마다 [머리][원천 위치]. 시작 원소는 그 메시의 레스트 구간 시작이다
        /// @brief 풀에 든 모프 메시(칸 순서)입니다. 레스트 노멀의 w 가 이 번호 + 1 입니다. 나간 메시의 칸은 nullptr 이고 `_freeSlot` 에 있습니다.
        vector<const Mesh*>                           _listMesh;
        vector<shared_ptr<const MeshDynamicVertices>> _listSlotUploaded; ///< 칸마다 올린 동적 정점 벌(동적 메시가 아니면 비어 있다)
        IDAllocator<uint32, IDPolicy::Reuse>          _freeSlot;
        SpanPool                                      _spans;           ///< 모프 메시 내용 토큰 → 레스트 구간 · 칸(집합 비교 · 펜스 지연 반납 · 다시 꾸릴 용량)
        vector<GPUMorphVertex>                        _listScratchRest; ///< 다시 꾸릴 때 올릴 레스트 버퍼 전체(빈 자리는 0)
        vector<RHIBufferCopyRegion>                   _listScratchRegion;
        vector<FillChunk>                             _listScratchFillChunk;
        vector<RHIBufferCopyRegion>                   _listScratchPositionRegion;
        vector<PositionFill>                          _listScratchPositionFill;
        /// @brief 지난 `updatePrograms` 가 칸마다 본 주인과 프로그램 번호입니다. 비우면 다음 호출이 표를 통째로 다시 짓는다.
        vector<ProgramSlot> _listProgramSlot;
        /// @brief 프로그램 버퍼의 사본([칸 표][프로그램 · 이웃 표])입니다. 칸만 바뀐 프레임은 그 칸만 고쳐 올린다.
        vector<float4> _listProgram;
        /// @brief `_listProgram` 에 든 이웃 표입니다. 주인이 나가도 다음에 통째로 다시 지을 때까지 남아 같은 격자의 새 천이 쓴다.
        vector<NeighborTable>       _listNeighborTable;
        vector<RHIBufferCopyRegion> _listScratchProgramRegion;
    };

    /**
     * @class GPUSkinSourcePool
     * @brief 스킨 원본(스킨 데이터 번호)마다의 레스트 · 역 바인드와 모프 차이 · 가중치 구간입니다. 같은 원본을 쓰는 인스턴스가 한 벌을 나눠 쓴다. 파일 머리말 "스킨 원본의 구간 갱신" 참고.
     */
    class GPUSkinSourcePool
    {
    public:
        static constexpr uint32 kRestSpan      = 0u; ///< 레스트 구간(레스트 버퍼, 그릴 정점 수 = LOD 0 + 낮은 단계)
        static constexpr uint32 kBindDeltaSpan = 1u; ///< [역 바인드][모프 차이] 구간(레스트 버퍼, 본 수 + 차이 수)
        static constexpr uint32 kWeightSpan    = 2u; ///< 가중치 구간(가중치 버퍼, 그릴 정점 수)
        /** @brief 스킨 원본 정책입니다. 스킨 데이터 번호마다 구간 셋이고, 레스트 · 역 바인드와 차이는 레스트 버퍼 할당기(0), 가중치는 가중치 버퍼 할당기(1)에서 받는다. */
        struct SpanPolicy
        {
            using Key                               = IdentityToken;
            static constexpr uint32 kSpanCount      = 3u;
            static constexpr uint32 kAllocatorCount = 2u;
            struct Payload
            {
                const Mesh* _pMesh{ nullptr };         ///< 이번 update 에서 본 대표 메시(그 호출 동안만 유효합니다)
                uint32      _arrOldBase[kSpanCount]{}; ///< `repack` 안에서만 쓰는 옛 버퍼의 구간 시작. 옛 버퍼에 내용이 없으면 `kInvalidPoolBase`
            };
            static constexpr uint32 getAllocatorOf( uint32 span ) { return span == kWeightSpan ? 1u : 0u; }
        };
        using SpanPool = GPUSpanPool<SpanPolicy>;
        using Entry    = SpanPool::Entry;

        /**
         * @brief 스킨 원본 집합을 맞춥니다. 새로 들어온 원본은 렌더 프록시에서 제 구간으로 가는 GPU 복사를 쌓고, 나간 원본의 구간은 미뤄 돌려받습니다.
         * @details 프록시(`MeshRenderData::isRHIValid`)가 없는 새 메시는 넣지 않는다. 오류를 한 번 남기고 그 메시는 그리지 않는다.
         */
        void update( IRHIDevice* pDevice, const vector<Mesh*>& listSkinMesh );
        /** @brief 지난 `update` 가 프록시가 없어 넣지 못한 메시 가운데 이제 넣을 수 있는 것이 있으면 true 입니다. 목록이 그대로여도 `update` 를 다시 부릅니다. */
        [[nodiscard]] bool isMissingSourceReady( const vector<Mesh*>& listSkinMesh ) const;
        /** @brief 쌓인 복사(프록시 → 풀, 옛 버퍼 → 새 버퍼)를 @p cmd 에 기록하고 옛 버퍼를 지연 해제합니다(`GPUDeformPool::recordPendingCopies`). */
        void recordPendingCopies( IRHICommandList& cmd, IRHIDevice& device );
        /** @brief 버퍼와 집합을 놓습니다. */
        void release( IRHIDevice* pDevice );

        /** @brief @p mesh 의 원본이 받은 구간입니다. 풀에 없거나 상한 때문에 자리를 받지 못했으면 nullptr 입니다. */
        [[nodiscard]] const Entry* findPlaced( const Mesh& mesh ) const;
        /** @brief 업로드한 원본의 정점 수 합입니다. */
        [[nodiscard]] uint32 getVertexCount() const { return _vertexCount; }
        /** @brief 레스트 · 역 바인드 · 차이 버퍼입니다(원소 하나가 float4 셋). */
        const RHIStructuredBuffer& getRestBuffer() const { return _restBuffer; }
        /** @brief 가중치 버퍼입니다(정점 하나가 float4 셋). */
        const RHIStructuredBuffer& getWeightBuffer() const { return _weightBuffer; }

    private:
        /// @brief 스킨 원본 버퍼 상한과 최소 용량(원소 수, 하나 = 48바이트)입니다. 상한을 넘는 원본은 오류를 남기고 그 메시는 그리지 않습니다.
        static constexpr uint32 kMaxElements = 16u * 1024u * 1024u;
        static constexpr uint32 kMinElements = 4u * 1024u;

        /** @brief 구간 @p span 이 든 버퍼입니다(`SpanPolicy::getAllocatorOf` 와 같은 나눔). */
        const RHIStructuredBuffer& getBufferOf( uint32 span ) const { return span == kWeightSpan ? _weightBuffer : _restBuffer; }
        /** @brief 풀이 담는 메시(스킨과 정점이 있다)면 true 입니다. */
        static bool isSource( const Mesh* pMesh );
        /** @brief 원본의 프록시 버퍼에서 받은 구간으로 가는 복사(레스트 · 역 바인드와 차이 · 가중치)를 쌓습니다. */
        void queueSource( const Entry& source );
        /** @brief 버퍼와 쌓인 복사를 놓습니다. */
        void releaseBuffers( IRHIDevice* pDevice );
        /** @brief 원본 구간을 더 큰 새 버퍼에 앞에서부터 다시 잇습니다. 옛 버퍼에 있던 원본은 옛 버퍼에서, 나머지는 프록시에서 복사합니다. */
        void repack( IRHIDevice* pDevice );
        /** @brief 옛 구간(`Payload::_arrOldBase`)이 있는 원본마다 옛 버퍼 → 지금 버퍼 복사를 쌓습니다. */
        void queueOldPoolCopies( RHIBufferHandle oldRestBuffer, RHIBufferHandle oldWeightBuffer );
        /** @brief 다시 꾸려 비운 옛 버퍼를 놓습니다. */
        void releaseRetiredBuffers( IRHIDevice* pDevice );

    private:
        RHIStructuredBuffer _restBuffer;
        RHIStructuredBuffer _weightBuffer;
        /// @brief 풀에 든 스킨 원본(스킨 데이터 번호 → 구간 셋, 단위 = 원소 하나)입니다.
        SpanPool                    _spans;
        vector<GPUPendingCopy>      _listPendingCopy;            ///< 다음 프레임 업로드 단계가 기록할 복사(프록시 → 풀, 옛 버퍼 → 새 버퍼, 쌓인 순서)
        vector<RHIStructuredBuffer> _listRetiredBuffer;          ///< 다시 꾸려 비운 옛 버퍼. 그것을 읽는 복사를 기록한 뒤 지연 해제한다
        uint32                      _vertexCount{ 0 };           ///< 자리를 받은 원본의 정점 수 합
        uint8                       _bSourceMissing{ SW_FALSE }; ///< 지난 `update` 에 프록시가 없어 넣지 못한 메시가 있다
    };

    /**
     * @class GPUSkinInstanceTable
     * @brief 결과 구간을 받은 스킨 인스턴스의 표 · 칸 표 · 팔레트와, 두 벌 결과 가운데 이번 · 지난 벌입니다(`GPUDeformPool` 의 뒤 구간).
     */
    class GPUSkinInstanceTable
    {
    public:
        /** @brief 배치를 정하는 요청입니다. 네 목록은 같은 순서 · 같은 길이다(`GPUDeformPool::update` 의 스킨 인자). */
        struct Request
        {
            const vector<Mesh*>&                      _listMesh;
            const vector<AnimationSkinAllocationKey>& _listSlot;
            const vector<uint32>&                     _listLOD;
            const vector<uint8>&                      _listOptional;
        };

        /** @brief 지난 `rebuild` 와 같은 배치가 나올 요청이면 true 입니다. 없어도 되는 칸 표시는 지난 배치가 모자랐을 때만 배치를 정한다. */
        [[nodiscard]] bool isSameRequest( const Request& request ) const;
        /** @brief 지난 요청을 잊어 다음 `isSameRequest` 가 거짓이 되게 합니다(지난 업로드가 `Busy` 였다). */
        void invalidateRequest() { _listBuiltContentID.clear(); }
        /**
         * @brief 스킨 메시마다 인스턴스 행(결과 구간 · 원본 구간 · 팔레트 시작)과 칸 표를 다시 만듭니다. 버퍼는 `ensureBuffers` 가 맞춘다.
         * @param vertexBase 결과 버퍼에서 스킨 구간이 시작하는 정점(모프 용량)입니다.
         */
        void rebuild( const Request& request, const GPUSkinSourcePool& sources, const GPUMorphRestPool& morphs, uint32 vertexBase, uint32 maxVertexCount );
        /** @brief 인스턴스 표 · 칸 표를 올리고 포즈 · 팔레트 버퍼의 용량을 맞춥니다. 못 만든 것은 오류로 남깁니다. */
        void ensureBuffers( const RHIUploadPhase& phase, RHIBusyRetry& uploadRetry );
        /** @brief 배치가 그대로인 프레임에 칸 표의 지난 시작만 맞춥니다(배치를 다시 놓은 다음 프레임에 한 번 올린다). */
        void refreshPreviousStarts( const RHIUploadPhase& phase, RHIBusyRetry& uploadRetry );
        /** @brief 벌이 통째로 옮겨졌다고 표시합니다(결과 버퍼를 새로 만들었다). 다음 `advanceHistory` 가 모든 칸의 기록을 버린다. */
        void invalidateHistory() { _bResultMoved = SW_TRUE; }
        /** @brief 이번 프레임 포즈를 인스턴스 순서로 올립니다(`GPUDeformPool::uploadSkinPalettes`). */
        void uploadPalettes( const RHIUploadPhase& phase, const vector<GPUSkinPalette>& listPalette, const vector<float4>* pListRow, const vector<float32>* pListMorphWeight );
        /** @brief 버퍼만 놓습니다. */
        void releaseBuffers( IRHIDevice* pDevice );
        /** @brief 버퍼와 배치 · 기록을 모두 놓습니다. */
        void release( IRHIDevice* pDevice );

        /** @brief 쓰는 벌을 바꿉니다(`GPUDeformPool::advanceSkinHistory`). */
        void advanceHistory();
        /** @brief 이번 프레임에 스키닝 컴퓨트를 기록했다고 표시합니다. */
        void markDispatched() { _bDispatchedSinceAdvance = SW_TRUE; }
        /** @brief 이번 프레임에 쓰는 벌의 이동(정점)입니다. */
        [[nodiscard]] uint32 getCurrentShift() const { return _parity * _halfCapacity; }
        /** @brief 지난 프레임 결과가 든 벌의 이동(정점)입니다. 기록이 없으면 `kInvalidPoolBase` 입니다. */
        [[nodiscard]] uint32 getPreviousShift() const { return _bHistoryValid != SW_FALSE ? ( 1u - _parity ) * _halfCapacity : kInvalidPoolBase; }

        /** @brief 셰이더가 읽을 인스턴스 표 · 포즈와 읽고 쓸 팔레트가 있으면 true 입니다. */
        [[nodiscard]] bool isDispatchable() const
        {
            const bool bPaletteReady = _paletteBuffer._srv != kInvalidDescriptorIndex && _paletteBuffer._uav != kInvalidDescriptorIndex;
            return _boneCount > 0 && bPaletteReady && _rowBuffer._srv != kInvalidDescriptorIndex && _poseBuffer._srv != kInvalidDescriptorIndex;
        }
        /** @brief 이번 배치의 정점 수(모든 인스턴스의 합)입니다. */
        [[nodiscard]] uint32 getVertexCount() const { return _vertexCount; }
        /** @brief 스킨 구간 한 벌의 길이(정점, 빈 꼬리 포함)입니다. 인원이 조금 바뀌어도 그대로라 지난 벌이 제자리에 남는다. */
        [[nodiscard]] uint32 getHalfCapacity() const { return _halfCapacity; }
        /** @brief 팔레트의 본 수(모든 인스턴스의 합)입니다. */
        [[nodiscard]] uint32 getBoneCount() const { return _boneCount; }
        /** @brief 본 행 뒤 프레임 값 구간의 float4 원소 수입니다. */
        [[nodiscard]] uint32 getFrameElementCount() const { return ( _frameValueCount + 3u ) / 4u; }
        /** @brief 결과 구간을 받은 인스턴스 수입니다. */
        [[nodiscard]] uint32 getInstanceCount() const { return static_cast<uint32>( _listRow.size() ); }
        /** @brief 칸 표의 칸 수(가장 큰 칸 + 1)입니다. */
        [[nodiscard]] uint32 getResultOffsetCount() const { return static_cast<uint32>( _listResultOffset.size() ); }
        /** @brief 인스턴스 표 버퍼입니다. */
        const RHIStructuredBuffer& getRowBuffer() const { return _rowBuffer; }
        /** @brief 포즈 버퍼입니다. */
        const RHIStructuredBuffer& getPoseBuffer() const { return _poseBuffer; }
        /** @brief 팔레트 버퍼입니다. */
        const RHIStructuredBuffer& getPaletteBuffer() const { return _paletteBuffer; }
        /** @brief 칸 → 결과 시작 표입니다. */
        const RHIStructuredBuffer& getResultOffsetBuffer() const { return _resultOffsetBuffer; }

    private:
        /** @brief 인스턴스를 놓는 동안 바뀌지 않는 것들과 다음 자리입니다. */
        struct Placement
        {
            const GPUSkinSourcePool& _sources;
            const GPUMorphRestPool&  _morphs;
            uint32                   _vertexBase{ 0 };
            uint32                   _maxVertexCount{ 0 };
            uint32                   _nextResult{ 0 }; ///< 스킨 구간 안에서 다음 인스턴스의 결과 시작(정점)
        };

        /** @brief 칸 하나의 결과 자리와 그 주인입니다. 주인이 같아야 지난 결과를 지난 위치로 읽는다. */
        struct SlotResult
        {
            IdentityToken _contentID{};
            uint32        _generation{ 0 }; ///< `AnimationSkinAllocationKey::_generation`
            uint32        _firstVertex{ 0 };
            uint32        _vertexCount{ 0 };
            uint32        _resultStart{ kInvalidPoolBase };

            bool isSameOwner( const SlotResult& other ) const
            {
                const bool bSameRange = _firstVertex == other._firstVertex && _vertexCount == other._vertexCount;
                return bSameRange && _generation == other._generation && _contentID == other._contentID;
            }
        };

        /** @brief 칸 표의 지난 시작을 `_listDrawnSlotResult` 에서 채웁니다. @return 바뀐 칸이 있으면 true 입니다. */
        [[nodiscard]] bool updatePreviousStarts();
        /** @brief 칸 표를 올립니다. */
        void uploadResultOffsets( const RHIUploadPhase& phase, RHIBusyRetry& uploadRetry );
        /** @brief 벌 용량을 이번 배치에 맞춥니다. 모자라면 1.5 배로 늘리고, 벌이 옮겨지면 기록을 버리게 표시한다. */
        void ensureHalfCapacity( uint32 vertexBase, uint32 maxVertexCount );
        /** @brief 놓은 스킨 인스턴스(줄 · 칸 표 · 팔레트 본 수)를 비웁니다. `place` 를 처음부터 다시 돌리기 앞에 부릅니다. */
        void clearRows();
        /**
         * @brief 스킨 인스턴스 하나를 @p placement 의 다음 자리에 놓고 그만큼 밀어 둡니다.
         * @return 예산이 모자라 못 놓았으면 그 정점 수입니다. 놓았거나 놓을 것이 아니면(스킨 없음 · 모프 구간의 메시 · 이미 든 칸 · 원본이 풀에 없음) 0 입니다.
         */
        [[nodiscard]] uint32 place( const Mesh* pMesh, const AnimationSkinAllocationKey& skinKey, uint32 lodIndex, Placement& placement );
        /** @brief 포즈 · 팔레트 버퍼의 float4 원소 수입니다. 본 행 뒤에 인스턴스 프레임 값을 float 넷씩 싣는다. */
        uint32 getPaletteElementCount() const;

    private:
        RHIStructuredBuffer _rowBuffer;
        RHIStructuredBuffer _poseBuffer;    ///< CPU 가 프레임마다 올리는 모델 공간 본 행과 프레임 값
        RHIStructuredBuffer _paletteBuffer; ///< 컴퓨트가 `_poseBuffer` 에 역 바인드를 곱해 쓰는 팔레트(배치가 같다)
        RHIStructuredBuffer _resultOffsetBuffer;
        /// @brief 스킨 칸 → 결과 시작 · 단계 첫 정점입니다. 칸 번호가 자리이고 결과가 없는 칸은 시작이 `kInvalidPoolBase` 다. `_resultOffsetBuffer` 에 그대로 올린다.
        vector<GPUSkinResultOffset> _listResultOffset;
        vector<SlotResult>          _listSlotResult;      ///< `_listResultOffset` 과 같은 칸의 주인
        vector<SlotResult>          _listDrawnSlotResult; ///< 마지막 `advanceHistory` 때의 `_listSlotResult` — 지난 벌의 배치다
        /// @brief 지난 `rebuild` 의 요청과 메시 내용 번호입니다(받은 그대로이며 풀에 들어가지 못한 것도 포함합니다).
        vector<AnimationSkinAllocationKey> _listBuiltSlot;
        vector<uint32>                     _listBuiltLOD;
        vector<uint8>                      _listBuiltOptional; ///< 지난 배치가 모자랐을 때만 견준다(`_bOverflowed`)
        vector<IdentityToken>              _listBuiltContentID;
        /// @brief 결과 구간을 받은 스킨 인스턴스(풀 순서)의 메시 · 칸과 그 테이블 줄입니다.
        vector<const Mesh*>        _listMesh;
        vector<uint32>             _listSlot;
        vector<GPUSkinInstanceRow> _listRow;
        /// @brief 인스턴스 버퍼에 올릴 낱말(줄 + 묶음 → 인스턴스 표)입니다. 배치가 바뀐 프레임에만 다시 짓는다.
        vector<uint32> _listScratchRowWord;
        /// @brief 칸에서 이번 프레임 팔레트 항목 위치를 찾는 표입니다(`uploadPalettes` 가 프레임마다 다시 채우며, 인스턴스마다 목록을 훑지 않기 위한 것입니다).
        vector<uint32> _listScratchPaletteIndex;
        uint32         _vertexCount{ 0 };
        uint32         _halfCapacity{ 0 }; ///< 한 벌의 길이(정점)
        uint32         _vertexBase{ 0 };   ///< 지난 배치의 스킨 구간 시작(모프 용량)
        uint32         _boneCount{ 0 };
        uint32         _frameValueCount{ 0 };                ///< 인스턴스 프레임 값(머리 + 모프 가중치)의 합(팔레트 뒤에 float4 로 싣는다)
        uint32         _parity{ 0 };                         ///< 이번 프레임에 스키닝이 쓰는 벌(0 앞 · 1 뒤, `advanceHistory` 가 바꾼다)
        uint8          _bResultMoved{ SW_TRUE };             ///< 지난 `advanceHistory` 뒤에 벌이 통째로 옮겨졌다(용량 · 시작 · 버퍼)
        uint8          _bLayoutRebuilt{ SW_FALSE };          ///< 지난 `advanceHistory` 뒤에 배치를 다시 놓았다
        uint8          _bPreviousMoved{ SW_FALSE };          ///< 칸 표에 지난 시작이 이번 시작과 다른 칸이 있다 — 다음 프레임에 표를 한 번 더 맞춘다
        uint8          _bDispatchedSinceAdvance{ SW_FALSE }; ///< 지난 `advanceHistory` 뒤에 스키닝을 디스패치했다
        uint8          _bHistoryValid{ SW_FALSE };           ///< 지난 벌에 지난 프레임의 결과가 있다
        uint8          _bOverflowed{ SW_FALSE };             ///< 지난 배치에서 스킨 인스턴스가 받은 차례로 다 들지 못했다 — 없어도 되는 칸 표시가 배치를 정했다
    };

    /**
     * @class GPUDeformPool
     * @brief 모프를 요청한 메시들의 레스트와 결과 정점, 스킨 원본과 인스턴스를 구조화 버퍼에 모읍니다. 렌더 스레드가 소유합니다.
     */
    class SW_API GPUDeformPool
    {
    public:
        GPUDeformPool()                                  = default;
        ~GPUDeformPool()                                 = default;
        GPUDeformPool( const GPUDeformPool& )            = delete;
        GPUDeformPool& operator=( const GPUDeformPool& ) = delete;

        /**
         * @brief 모프 메시와 스킨드 메시를 함께 받아 풀을 맞춥니다. 모프가 앞 구간, 스킨 인스턴스가 뒤 구간입니다. 프레임마다 한 번 부릅니다
         *        (돌려받은 모프 구간의 대기 번호가 이 호출 수입니다).
         * @details 세 가지를 따로 본다. 모프 집합이 바뀌면 들어온 모프 메시의 레스트만, 스킨 원본(스킨 데이터 번호) 집합이 바뀌면 원본 레스트와 가중치를,
         *          스킨 인스턴스 목록이 바뀌면 인스턴스 테이블만 다시 올린다. 셋 다 지난 프레임과 같으면 아무것도 하지 않는다. 결과 버퍼는 컴퓨트가 프레임마다 채우므로 배치가 바뀌어도 올릴 것이 없다.
         *          예산(@p maxVertexCount, `RenderSettings::_meshDeformPoolMaxVertices`)을 넘는 메시는 들어가지 못하고 오류를 남기며 그리지 않는다(레스트 포즈로 대신 그리지 않는다,
         *          GPUMeshBatchBinding::_bDeformRefused). 언리얼 스킨 캐시가 가득 차면 일반 경로로 되돌리는 것과 같다.
         *          스킨 인스턴스는 칸(@p listSkinSlot: `AnimationSkinAllocationKey`, @p listSkinMesh 와 같은 순서)마다 하나다. 지난 벌은 번호 · 세대 · 메시 · 단계가 모두 같을 때만 믿는다 —
         *          같은 프레임에 놓고 다시 받은 번호(같은 메시 · 같은 단계)는 세대가 달라 새 주인이 옛 주인의 지난 결과를 모션 벡터로 읽지 않는다. 결과 시작은 칸 → 시작 표(`getSkinResultOffsetBuffer`)로 정점 셰이더에 간다 —
         *          같은 메시를 그리는 캐릭터들이 메시 사본 없이 저마다의 결과를 읽는다. 칸마다 그리는 LOD 단계 하나만 변형한다(@p listSkinLOD, 무효면 모든 단계) —
         *          표의 시작은 그 단계 첫 정점만큼 앞당긴 값이라(부호 없는 덧셈으로 감긴다) 정점 셰이더의 정점 흐름 번호를 그대로 더한다. 낮은 단계는 모프를 걸지 않는다.
         *          스킨 인스턴스가 받은 차례로 모두 들면 그대로 놓는다. 예산이 모자라면 꼭 그리는 칸을 먼저 놓고, 결과가 없어도 되는 칸(@p listSkinOptional 이 `SW_TRUE` —
         *          어느 뷰의 절두체에도 없는 유닛)은 남는 자리에만 놓으며 못 든 것은 오류가 아니다. 그래서 상한은 장면의 스킨 칸 수가 아니라 화면에 든 칸의 정점 합에 걸린다.
         * @param listMorphMesh · listSkinMesh 소유하지 않는 포인터들입니다. 스냅샷 배치가 소유권을 가지고 있는 동안에만 유효합니다.
         * @param listSkinOptional @p listSkinMesh 와 같은 순서 · 같은 길이입니다(`GPUSkinPalette::_bOptional`).
         */
        void update( const RHIUploadPhase& phase, const vector<Mesh*>& listMorphMesh, const vector<Mesh*>& listSkinMesh, const vector<AnimationSkinAllocationKey>& listSkinSlot,
                     const vector<uint32>& listSkinLOD, const vector<uint8>& listSkinOptional, uint32 maxVertexCount );
        /**
         * @brief `update` 가 쌓은 스킨 원본 복사(새 원본은 프록시에서, 다시 꾸릴 때는 옛 버퍼에서)를 @p cmd 에 기록합니다. 프레임 업로드 단계(첫 리스트 앞)에서 부릅니다.
         * @details 그리지 않는 프레임은 부르지 않는다. 쌓인 복사는 다음에 그리는 프레임이 순서대로 기록한다.
         */
        void recordPendingCopies( IRHICommandList& cmd, IRHIDevice& device ) { _skinSources.recordPendingCopies( cmd, device ); }
        /**
         * @brief 모프 메시의 변형 프로그램(`Mesh::setGPUDeformProgram`)을 프로그램 버퍼에 맞춥니다. 어느 메시의 프로그램 번호도 그대로면 아무것도 하지 않습니다.
         * @details 버퍼 = [모프 메시 칸마다 float4 하나(x = 그 메시 프로그램의 시작 원소, 없으면 -1 · w = 동적 메시의 위치 구간 시작)][프로그램들]. 칸의 주인만 바뀌면(같은 격자의 천이 들고 남) 그 칸만 올린다. 레스트 노멀의 w 가 칸 번호 + 1 이라
         *          레스트를 다시 올리지 않고 프로그램만 바꿀 수 있다. `rebuild` 뒤 프레임마다 부릅니다.
         */
        void updateDeformPrograms( const RHIUploadPhase& phase ) { _morphRests.updatePrograms( phase ); }
        /** @brief 동적 메시의 새 벌을 올립니다(`GPUMorphRestPool::uploadDynamicRests`). `updateDeformPrograms` 뒤 프레임마다 부릅니다. */
        void uploadDynamicVertices( IRHIDevice& device, const vector<GPUDynamicMesh>& listDynamicMesh ) { _morphRests.uploadDynamicRests( device, listDynamicMesh, _uploadRetry ); }
        /**
         * @brief 이번 프레임 포즈를 풀의 스킨 인스턴스 순서로 올립니다. 팔레트 항목이 없는 메시는 바인드 자세를 씁니다.
         * @param pListRow 스냅샷의 본 행(모델 공간, 본 하나가 float4 셋)입니다. nullptr 이면 모두 바인드 자세입니다.
         */
        void uploadSkinPalettes( const RHIUploadPhase& phase, const vector<GPUSkinPalette>& listPalette, const vector<float4>* pListRow,
                                 const vector<float32>* pListMorphWeight = nullptr );

        /** @brief 모프 메시의 풀 시작 오프셋(정점 단위)을 반환합니다. 풀에 없으면 `kInvalidPoolBase` 입니다. 스킨 결과는 칸마다라 칸 표(`getSkinResultOffsetBuffer`)로 찾는다. */
        uint32 getBaseOf( const Mesh* pMesh ) const;
        /** @brief 스킨 칸 → 결과 시작 표입니다(칸 하나가 `GPUSkinResultOffset`, 못 든 칸은 시작이 `kInvalidPoolBase`). 정점 셰이더가 t14(g_SwSkinResultOffsets)로 읽는다. 스킨 인스턴스가 없으면 비어 있습니다. */
        const RHIStructuredBuffer& getSkinResultOffsetBuffer() const { return _skinInstances.getResultOffsetBuffer(); }
        /** @brief 칸 표의 칸 수(가장 큰 칸 + 1)입니다. */
        uint32 getSkinResultOffsetCount() const { return _skinInstances.getResultOffsetCount(); }
        /**
         * @brief 스킨 결과의 쓰는 벌을 바꿉니다. 프레임마다 한 번, `update` · `uploadSkinPalettes` 뒤 · 스키닝 디스패치 앞에 부릅니다.
         * @details 바꾸기 전 벌에 지난 프레임의 결과가 있는지(벌이 제자리이고 지난 프레임에 디스패치했는지)를 정한다(`getSkinPreviousShift`). 칸마다의 지난 자리는 칸 표가 싣는다.
         */
        void advanceSkinHistory() { _skinInstances.advanceHistory(); }
        /** @brief 이번 프레임에 스키닝 컴퓨트를 기록했다고 표시합니다(다음 `advanceSkinHistory` 가 지난 벌을 믿는 근거). */
        void markSkinDispatched() { _skinInstances.markDispatched(); }
        /** @brief 이번 프레임에 쓰는 벌의 이동(정점) — 칸 표의 결과 시작(앞 벌 기준)에 더한다. 스키닝 컴퓨트의 시작도 이만큼 옮긴다. */
        uint32 getSkinCurrentShift() const { return _skinInstances.getCurrentShift(); }
        /** @brief 지난 프레임 결과가 든 벌의 이동(정점)입니다. 기록이 없으면(벌이 옮겨짐 · 디스패치 없었음) `kInvalidPoolBase` 이고 셰이더는 이번 위치를 지난 위치로 쓴다. */
        uint32 getSkinPreviousShift() const { return _skinInstances.getPreviousShift(); }

        /** @brief 결과 버퍼입니다. 정점 셰이더가 SRV 로 읽습니다. */
        const RHIStructuredBuffer& getMorphBuffer() const { return _morph; }
        /** @brief 모프 메시의 레스트 버퍼입니다. 모프 컴퓨트가 SRV 로 읽습니다(진단 2와 3은 정점 셰이더에 그대로 바인딩합니다). */
        const RHIStructuredBuffer& getRestBuffer() const { return _morphRests.getRestBuffer(); }
        /** @brief 변형 프로그램 버퍼입니다(`updateDeformPrograms`). 모프 컴퓨트가 t1 로 읽습니다. 모프 메시가 없으면 비어 있습니다. */
        const RHIStructuredBuffer& getDeformProgramBuffer() const { return _morphRests.getProgramBuffer(); }
        /** @brief 동적 메시의 원천 위치 버퍼입니다(float4, 배치는 binding_slots.hlsli `SW_DYNAMIC_POSITION_HEADER_FLOAT4`). 모프 컴퓨트가 t2 로 읽습니다. 동적 메시가 없어도 모프 메시가 있으면 만들어 둔다. */
        const RHIStructuredBuffer& getDynamicPositionBuffer() const { return _morphRests.getDynamicPositionBuffer(); }
        /** @brief 결과 버퍼의 정점 용량(모프 + 스킨 두 벌)입니다. 정점 셰이더의 범위 검사 값입니다(g_SwMorphVertexCount). */
        uint32 getResultVertexCapacity() const { return _skinVertexBase + _skinInstances.getHalfCapacity() * 2u; }
        /** @brief 모프 구간(앞)의 길이(용량, 빈 자리 포함)입니다. 모프 컴퓨트가 이만큼 돕니다. */
        uint32 getMorphVertexCount() const { return _skinVertexBase; }
        /** @brief 스킨 구간이 시작하는 정점입니다. */
        uint32 getSkinVertexBase() const { return _skinVertexBase; }
        /** @brief 스킨 구간의 정점 수(모든 인스턴스의 합)입니다. */
        uint32 getSkinVertexCount() const { return _skinInstances.getVertexCount(); }
        /** @brief 스킨 팔레트의 본 수(모든 스킨 인스턴스의 합)입니다. */
        uint32 getSkinBoneCount() const { return _skinInstances.getBoneCount(); }
        /** @brief 팔레트의 본 행 뒤 프레임 값 구간의 float4 원소 수입니다. */
        uint32 getSkinFrameElementCount() const { return _skinInstances.getFrameElementCount(); }
        /** @brief 결과 구간을 받은 스킨 인스턴스 수입니다. */
        uint32 getSkinInstanceCount() const { return _skinInstances.getInstanceCount(); }
        /** @brief 업로드한 스킨 원본의 정점 수 합입니다. */
        uint32 getSkinSourceVertexCount() const { return _skinSources.getVertexCount(); }
        /** @brief 스킨 원본의 레스트 버퍼입니다(원소 하나가 float4 셋 — 원본마다 레스트 정점 구간과, 역 바인드 뒤에 모프 차이가 이어지는 구간이 있습니다). */
        const RHIStructuredBuffer& getSkinRestBuffer() const { return _skinSources.getRestBuffer(); }
        /** @brief 스킨 원본의 가중치 버퍼입니다(정점 하나가 float4 셋이며 가중치 4개, 원본 본 번호 4개, 모프 차이 구간(시작과 수)을 담습니다). */
        const RHIStructuredBuffer& getSkinWeightBuffer() const { return _skinSources.getWeightBuffer(); }
        /** @brief 스킨 인스턴스 테이블입니다(인스턴스 하나가 uint4 셋이며 `GPUSkinInstanceRow` 입니다. 뒤에 묶음 → 인스턴스 표가 붙는다). */
        const RHIStructuredBuffer& getSkinInstanceBuffer() const { return _skinInstances.getRowBuffer(); }
        /** @brief 스킨 포즈 버퍼입니다. 배치는 팔레트 버퍼와 같고 본 행이 모델 공간 행렬의 세 열입니다. 팔레트 컴퓨트(skin_palette.hlsl)만 읽습니다. */
        const RHIStructuredBuffer& getSkinPoseBuffer() const { return _skinInstances.getPoseBuffer(); }
        /**
         * @brief 스킨 팔레트 버퍼입니다(팔레트 컴퓨트가 쓰고 스키닝 컴퓨트가 읽는다). 앞은 본 구간(본 하나가 float4 `shaderslot::kSkinFloat4PerBone` 개 — 선형이면 행렬 세 열, 듀얼 쿼터니언이면 실수부 · 허수부 · 스케일)이고,
         *        그 뒤가 프레임 값 구간(float 를 넷씩 묶어 싣는다)입니다. 인스턴스마다 프레임 값은 머리 `shaderslot::kSkinFrameHeaderFloats` 개(첫 값이 스키닝 방식
         *        `SW_SKIN_METHOD_*`)와 그 뒤 모프 가중치(타깃 수만큼)이고, 시작 위치는 인스턴스 행이 든다(mesh_skin.hlsl 의 `loadFrameValue`).
         */
        const RHIStructuredBuffer& getSkinPaletteBuffer() const { return _skinInstances.getPaletteBuffer(); }
        /** @brief 컴퓨트가 쓸 수 있는 상태인지(레스트 SRV 와 결과 UAV 가 둘 다 있는지) 확인합니다. */
        bool isDispatchable() const;
        /** @brief 팔레트 · 스키닝 컴퓨트가 쓸 수 있는 상태인지(결과 UAV, 원본, 가중치, 인스턴스 테이블, 포즈, 팔레트가 있는지) 확인합니다. */
        bool isSkinDispatchable() const;

        /** @brief 버퍼를 해제합니다. 디바이스가 바뀌거나 종료될 때 부릅니다. */
        void release( IRHIDevice* pDevice );

    private:
        /** @brief 결과 버퍼와 스킨 인스턴스 표의 용량을 맞추고 못 만든 것을 오류로 남깁니다. */
        void ensureDeformBuffers( const RHIUploadPhase& phase );

    private:
        RHIStructuredBuffer  _morph; ///< 결과 버퍼([모프][스킨 앞 벌][스킨 뒤 벌])
        GPUMorphRestPool     _morphRests;
        GPUSkinSourcePool    _skinSources;
        GPUSkinInstanceTable _skinInstances;
        uint32               _skinVertexBase{ 0 }; ///< 모프 구간의 길이이자 스킨 구간의 시작
        RHIBusyRetry         _uploadRetry;         ///< `Busy` 로 받지 않은 갱신이 있으면 다음 update 가 처음부터 다시 꾸린다
    };
} // namespace sw
