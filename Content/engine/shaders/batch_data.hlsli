/**
 * batch_data.hlsli — 씬 배치 표 원소 하나(BatchData)의 정의. 그래픽스(binding.hlsli 의 g_SwBatches)와 컴퓨트(gpu_cull · instance_sort 의 g_BatchInfo)가 이 파일 하나를 쓴다.
 *
 * C++ 도 이 선언을 컴파일한다(`sw::shadermath::BatchData`, C++ 이름은 `GPUBatchInfo` 별칭 — GPUScene.h). 굽기 크기 표(shaderslot::kGPUStructSizes)는 이 sizeof 로 채운다.
 * 칸은 4 바이트 스무 개(80 바이트)다. 배치마다 다른 값이 표에 있어야 같은 PSO 의 배치들을 멀티 드로우 하나로 낼 수 있어 드로우마다의 루트 상수로 싣지 않는다.
 * 두 언어 갈래는 shader_shared.hlsli 가 고른다.
 */

#ifndef SW_ENGINE_BATCHDATA_HLSLI
#define SW_ENGINE_BATCHDATA_HLSLI

#include "shader_shared.hlsli"

#if defined( __cplusplus )
    #include "Core/Foundation/Constants.h"
    #include "Core/Math/VectorMath.h"
#endif

SW_SHADER_SHARED_BEGIN

struct BatchData
{
    // 3 성분 벡터를 맨 앞 16 바이트 경계에 둔다(GL std430 — ShaderBindingValidator::validateStructuredElementLayouts). 메시 공간 경계(언리얼 FBoxSphereBounds) — 컬링이 인스턴스 월드 행렬로 상자를 옮겨 절두체 · 가림을 상자로 판정한다(구보다 가늘고 긴 물체에서 훨씬 촘촘하다).
    // 컴포넌트 여유(스킨드 · VAT 의 큰 구)는 인스턴스 구 반지름 ÷ 메시 구 반지름(1 이상)을 상자에 곱한다.
    float3 _localBoundsCenter SW_SHADER_SHARED_VALUE_INIT; // 상자 중심(= 구 중심)
    float _localBoundsRadius  SW_SHADER_SHARED_VALUE_INIT; // 상자 중심 기준 구 반지름. 0 이면 상자가 없다(구로만 판정)
    float3 _localBoundsExtent SW_SHADER_SHARED_VALUE_INIT; // 상자 반 크기
    uint _instanceBase        SW_SHADER_SHARED_VALUE_INIT; // 인스턴스 버퍼(또는 가시 목록)에서 이 배치의 시작
    uint _instanceCount       SW_SHADER_SHARED_VALUE_INIT; // CPU 가 센 개수 (컬링은 간접 인자에 자기 개수를 따로 만든다)
    uint _sortMode            SW_SHADER_SHARED_VALUE_INIT; // 컬링 전용 (C++ GPUBatchSortMode) — 0 없음(불투명), 1 압축 뒤 CPU 순서로 되돌림(한 디스패치), 2 같은 일을 여러 디스패치로(큰 배치)
    // 모프 정점 풀에서 이 배치 메시의 시작(정점 단위). kInvalidIndex = 모프 안 함
    uint _morphVertexBase SW_SHADER_SHARED_DEFAULT( constant::invalid_index::kUint32 );
    // 정점 풀(C++ GPUMeshVertexPool)에서 이 배치 메시의 시작 (간접 인자의 baseVertex, 풀 밖의 메시는 0). SV_VertexID 가 이 값을 포함하는지는 API 마다 다르다 — MorphPool::computeElement 참고
    uint _baseVertex SW_SHADER_SHARED_VALUE_INIT;
    // 정점 애니메이션(VAT) 표에서 이 메시의 머리 원소. kInvalidIndex = VAT 없음 (InstanceData::loadAnimatedVertex)
    uint _vertexAnimationBase SW_SHADER_SHARED_DEFAULT( constant::invalid_index::kUint32 );
    // 가시 목록(g_VisibleInstanceIDs) 안에서 이 배치 구간의 시작(C++ GPUMeshBatch::_visibleBase). 인스턴스 구간(_instanceBase)과 다른 축이다 — LOD 그룹이 없으면 둘이 같다
    uint _visibleBase SW_SHADER_SHARED_VALUE_INIT;

    uint _lodLevelCount SW_SHADER_SHARED_VALUE_INIT; // LOD 그룹의 머리 배치(단계 0)의 단계 수(C++ GPUMeshBatch::_lodLevelCount). 0 = 그룹이 아니다 — 컬링이 인스턴스의 머리 배치 행에서 읽는다
    float _lodError     SW_SHADER_SHARED_VALUE_INIT; // LOD 그룹의 낮은 단계 배치 행: 그 단계의 단순화 오차(메시 공간 단위). 컬링이 머리 + 단계 번호 행에서 읽는다

    float _uvDensity      SW_SHADER_SHARED_VALUE_INIT; // UV 한 단위가 덮는 메시 공간 길이(C++ Mesh::getUVDensity, 0 이면 UV 가 없다) — 머티리얼 변위가 원래 꼭짓점의 높이 밉을 고른다(material_displacement.hlsli)
    float _meanEdgeLength SW_SHADER_SHARED_VALUE_INIT; // 메시 공간 평균 변 길이(C++ Mesh::getMeanEdgeLength, 같은 쓰임)
    // 간접 인자 압축 구간의 머리 배치(kInvalidIndex = 압축하지 않는다, C++ GPUScene::collectCompactSegments) — gpu_cull.hlsl SW_CULL_COMPACT_ARGS
    uint _compactHead  SW_SHADER_SHARED_DEFAULT( constant::invalid_index::kUint32 );
    uint _compactCount SW_SHADER_SHARED_VALUE_INIT; // 머리 배치 행: 구간의 배치 수(그 밖의 행은 0)

#if !defined( __cplusplus )
    static BatchData load( uint batchIndex ); // 정의는 binding.hlsli(배치 표 g_SwBatches 를 읽는다)
#endif
};

SW_SHADER_SHARED_END

#endif // SW_ENGINE_BATCHDATA_HLSLI
