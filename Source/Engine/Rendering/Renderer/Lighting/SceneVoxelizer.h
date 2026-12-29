/**
 * @file SceneVoxelizer.h
 * @brief 씬의 정적 불투명 메시를 점유 복셀로 칠할 장면(`SceneVoxelizeInput`)을 모으고, GPU 가 칠할 일(`scene_voxelize.hlsl` 의 입력 행)을 짭니다.
 * @details 실시간 프로브 갱신(R6)이 GPU 에서 광선을 쏠 장면 표현을 만든다. 모으는 것은 프리미티브 레지스트리의 메시 컴포넌트 중 불투명 · 보이는 · 스킨 없는 것이다
 *          (스킨 메시와 반투명은 빛을 가리지 않는다, 한계로 둔다). 칠하기는 GPU 가 한다. 렌더 프록시의 위치 흐름을 복사한 버퍼와 CPU 인덱스(LOD 0)를 컴퓨트가 읽어 격자의 점유 비트에
 *          원자 OR 로 쓴다. CPU 정점을 읽지 않는다(R-15). 면의 반사율은 메시가 아니라 볼륨 한 값이다(`LightProbeVolumeComponent::getBounceAlbedo` — 베이커와 같은 규칙).
 *
 *          래스터가 아니라 컴퓨트인 까닭: 픽셀 셰이더의 3D UAV 원자 쓰기는 다섯 백엔드에 없다 — WGSL 의 원자 형식은 workgroup 변수와 read_write 저장 버퍼뿐이다
 *          (https://www.w3.org/TR/WGSL/#atomic-types). 구조 버퍼의 원자 연산은 다섯 백엔드 모두의 컴퓨트에 있다(HLSL SM 5 —
 *          https://learn.microsoft.com/windows/win32/direct3dhlsl/interlockedor). 삼각형 토막마다 스레드 하나가 노멀의 가장 큰 축으로 투영한 칸(3 축 투영 — 기하 셰이더 없음)을 돌며
 *          그 칸 기둥에서 평면이 지나는 층만 분리축으로 판정한다 — 보존 래스터 없이 보수적이고, 예전 CPU 복셀화와 같은 칸이 켜진다.
 *          능력은 컴퓨트(`RHICapabilities::_bCompute`) 하나다 — 없으면 PSO 가 없고 프로브 갱신이 오류로 알린다(`RealtimeProbeUpdater::prepare`).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/AABB.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/Lighting/SceneVoxelizeInput.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

namespace sw
{
    class Material;
    class Mesh;
    class PrimitiveRegistry;
    struct MeshDynamicVertices;

    /** @brief 이번에 칠할 격자 하나입니다 — 장면, 복셀 버퍼 안의 자리, 그 자리에 이미 칠해진 지난 장면. */
    struct SceneVoxelizeTarget
    {
        const SceneVoxelizeInput* _pScene{ nullptr };
        const SceneVoxelizeInput* _pPainted{ nullptr };                                      ///< 지금 자리에 칠해져 있는 장면 — nullptr 이면 격자 전체를 새로 칠한다
        uint32                    _wordOffset{ 0 };                                          ///< 점유 단어의 첫 단어
        uint32                    _emissionOffset{ 0 };                                      ///< 발광 단어의 첫 단어. 발광 칸이 없으면 `SceneVoxelizer::kNoEmission`
        uint32                    _staticWordOffset{ constant::invalid_index::kUint32 };     ///< 정적 사본의 점유 첫 단어(`SceneVoxelizer::kNoStaticCopy` 면 움직이는 층이 없는 장면 — 그 자리에 바로 칠한다)
        uint32                    _staticEmissionOffset{ constant::invalid_index::kUint32 }; ///< 정적 사본의 발광 첫 단어(`kNoEmission` 이면 없다)
    };

    /**
     * @brief GPU 가 칠할 일 한 벌입니다 — 네 디스패치(지우기 → 칠하기 → 되돌리기 → 움직이는 것 칠하기)의 입력 행과, 그 일이 읽는 메시의 정점 · 인덱스 자리입니다.
     * @details 움직이는 층이 없는 장면은 앞의 둘만 쓴다. 움직이는 층이 있으면 앞의 둘은 정적 사본에 쓰고, 되돌리기가 바뀐 구간의 정적 사본을 읽을 자리로 옮긴 뒤 움직이는 메시를 그 위에 칠한다.
     */
    struct SceneVoxelizePlan
    {
        /** @brief 칠하기가 읽는 메시 하나입니다(같은 메시는 한 번). */
        struct MeshSpan
        {
            shared_ptr<Mesh>                      _mesh{};
            uint32                                _firstVertex{ 0 };   ///< 위치 버퍼 안의 첫 정점
            uint32                                _firstIndex{ 0 };    ///< 인덱스 버퍼 안의 첫 인덱스
            shared_ptr<const MeshDynamicVertices> _pDynamicVertices{}; ///< 동적 메시의 정점 벌(`SceneVoxelSource`). 정적 메시는 nullptr
        };

        vector<float4>   _listClearRow{};   ///< 지우기 디스패치의 입력 행(칸마다 스레드 하나)
        vector<float4>   _listPaintRow{};   ///< 칠하기 디스패치의 입력 행(삼각형 토막마다 스레드 하나)
        vector<float4>   _listRestoreRow{}; ///< 되돌리기 디스패치의 입력 행(칸마다 스레드 하나)
        vector<float4>   _listMovingRow{};  ///< 움직이는 것 칠하기 디스패치의 입력 행(삼각형 토막마다 스레드 하나)
        uint32           _clearThreadCount{ 0 };
        uint32           _paintThreadCount{ 0 };
        uint32           _restoreThreadCount{ 0 };
        uint32           _movingThreadCount{ 0 };
        vector<MeshSpan> _listMesh{};
        uint32           _vertexCount{ 0 }; ///< 위치 버퍼에 든 정점 수
        uint32           _indexCount{ 0 };  ///< 인덱스 버퍼에 든 인덱스 수
        /// @brief `planVoxelize` 의 작업 배열입니다. 계획과 함께 프레임을 넘어 쥐어 칸을 다시 쓴다(`clear` 가 비운다).
        unordered_map<const Mesh*, uint32> _mapSpanScratch{};
        vector<SceneVoxelGrid::CellRange>  _listRangeScratch{};

        /** @brief 다시 칠할 구간이 없으면 true 입니다. */
        bool isEmpty() const { return _clearThreadCount == 0 && _restoreThreadCount == 0; }
        /** @brief 내용을 비웁니다. 저장소는 남기고 메시 참조는 놓는다. */
        void clear()
        {
            _listClearRow.clear();
            _listPaintRow.clear();
            _listRestoreRow.clear();
            _listMovingRow.clear();
            _clearThreadCount   = 0;
            _paintThreadCount   = 0;
            _restoreThreadCount = 0;
            _movingThreadCount  = 0;
            _listMesh.clear();
            _vertexCount = 0;
            _indexCount  = 0;
            _mapSpanScratch.clear();
            _listRangeScratch.clear();
        }
    };

    /** @brief 씬의 메시를 복셀 장면으로 모으고 GPU 칠하기를 짜는 도구입니다(전부 static). */
    class SW_API SceneVoxelizer
    {
    public:
        static constexpr uint32 kJobRowCount    = SW_VOXEL_JOB_ROW_COUNT;  ///< 일 하나의 행 수(scene_voxelize.hlsl kJobRowCount — 값은 binding_slots.hlsli 12 절)
        static constexpr uint32 kThreadsPerRow  = 1u << 20u;               ///< 디스패치 한 줄의 스레드 수 — 한 축의 그룹 상한 65535(D3D11 · D3D12 · WebGPU 기본 · Vulkan 최소 보장)에 그룹 크기를 곱한 것보다 작다. 머리 행이 셰이더에 싣는다
        static constexpr uint32 kNoEmission     = SW_VOXEL_NO_EMISSION;    ///< 발광 칸이 없는 격자의 발광 단어 번호(scene_voxelize.hlsl · probe_update.hlsl kNoEmission)
        static constexpr uint32 kJobModePaint   = SW_VOXEL_JOB_MODE_PAINT; ///< 입력 행 머리의 일 종류 — 칠하기(scene_voxelize.hlsl kMode*)
        static constexpr uint32 kJobModeClear   = SW_VOXEL_JOB_MODE_CLEAR;
        static constexpr uint32 kJobModeRestore = SW_VOXEL_JOB_MODE_RESTORE;        ///< 정적 사본에서 되돌리기
        static constexpr uint32 kNoStaticCopy   = constant::invalid_index::kUint32; ///< 정적 사본이 없는 격자의 정적 단어 번호

        /** @brief 1 차원 스레드를 한 줄 `kThreadsPerRow` 씩 접은 디스패치 스레드 수(가로 x, 세로 y)입니다. */
        struct DispatchSize
        {
            uint32 _x{ 0 };
            uint32 _y{ 0 };
        };
        /**
         * @brief 스레드 @p threadCount 개를 한 축 그룹 상한(65535) 안으로 접은 디스패치 크기입니다. 셰이더는 y × kThreadsPerRow + x 로 번호를 되찾고 @p threadCount 이상이면 돌아간다.
         * @details 복셀 칠하기(scene_voxelize.hlsl)와 프로브 갱신(probe_update.hlsl)이 같이 쓴다. 언리얼 `FComputeShaderUtils::GetGroupCountWrapped` 와 같은 자리다.
         */
        [[nodiscard]] static constexpr DispatchSize computeDispatchSize( uint32 threadCount )
        {
            return DispatchSize{ threadCount < kThreadsPerRow ? threadCount : kThreadsPerRow, threadCount / kThreadsPerRow + ( threadCount % kThreadsPerRow != 0 ? 1u : 0u ) };
        }
        /** @brief 정수 넷을 float4 행의 비트로 싣습니다(셰이더는 asuint 로 읽는다). 복셀 칠하기와 프로브 갱신의 입력 행이 같이 쓴다. */
        [[nodiscard]] static float4 packBits( uint32 x, uint32 y, uint32 z, uint32 w );

        /**
         * @brief 상자 @p bounds 를 덮는 격자와 레지스트리의 메시를 모은 장면을 만듭니다.
         * @param pSceneDefault 씬 기본 머티리얼 — 머티리얼이 비어 있는 메시는 렌더러처럼 이것으로 그려진다(`Material::resolveDrawMaterial`)
         * @param cellSize 목표 칸 크기(m) — 상자가 크면 `SceneVoxelGrid::make` 가 키운다
         * @return 모은 장면. 상자가 유효하지 않으면 격자가 빈 장면이다.
         */
        [[nodiscard]] static SceneVoxelizeInput makeScene( const PrimitiveRegistry& primitives, Material* pSceneDefault, const AABB& bounds, float32 cellSize );
        /**
         * @brief 등록 · 해제됐거나 움직였거나 모습이 바뀐 칸(`PrimitiveRegistry::collectMeshChanges`)인 @p listChangedSlot 만 다시 모읍니다(같은 칸이 여럿이어도 된다). 칠한 결과가 바뀌면 true 입니다.
         * @details 가리개가 아니거나 격자 밖인 칸의 변화(투사체 · 반투명 · 먼 스폰)와 같은 것으로 다시 든 칸은 건너뛴다 — 장면이 그대로라 GPU 가 다시 칠하지 않는다.
         *          칠해 둔 칸이 처음 바뀌면 정적 층에서 움직이는 층으로 옮기고, 그 뒤로는 움직이는 목록만 고친다(정적 층은 지난 장면과 나눠 든다).
         */
        [[nodiscard]] static bool updateScene( SceneVoxelizeInput& inoutScene, const PrimitiveRegistry& primitives, Material* pSceneDefault, const vector<uint32>& listChangedSlot );
        /**
         * @brief 머티리얼 값이 바뀌어 다시 모아야 할 메시 칸을 @p inoutListSlot 뒤에 덧붙입니다(`updateScene` 의 입력). 값 변경은 메시 칸의 변경 기록에 남지 않는다.
         * @param pListChangedOwner 바뀐 머티리얼 · 인스턴스 주소(`MaterialChangeLog::collectChangedOwners` — 정렬된 목록). nullptr 이면 무엇이 바뀌었는지 모르는 것이라 발광 칸이 있는 머티리얼의 메시를 모두 붙인다
         */
        static void appendMaterialChangeSlots( const PrimitiveRegistry& primitives, Material* pSceneDefault, const vector<const void*>* pListChangedOwner, vector<uint32>& inoutListSlot );
        /**
         * @brief 지난 장면 @p painted 를 칠한 격자를 @p scene 으로 바꾸려면 다시 칠할 정적 층의 칸 구간들을 @p outListRange 에 적습니다(바뀐 원천이 덮던 · 덮는 구간).
         * @details 격자 모양이나 발광 목록(순위)이 다르거나 구간들의 칸 합이 격자보다 많으면 격자 전체 하나다. 바뀐 것이 없으면 빈 목록이다.
         */
        static void collectDirtyRanges( const SceneVoxelizeInput& painted, const SceneVoxelizeInput& scene, vector<SceneVoxelGrid::CellRange>& outListRange );
        /** @brief 움직이는 층의 바뀐 원천이 덮던 · 덮는 구간들을 @p inoutListRange 뒤에 덧붙입니다. 구간의 칸 합이 격자보다 많으면 격자 전체 하나로 바꿉니다. */
        static void appendMovingRanges( const SceneVoxelizeInput& painted, const SceneVoxelizeInput& scene, vector<SceneVoxelGrid::CellRange>& inoutListRange );
        /**
         * @brief 월드 상자 @p box 인 메시의 삼각형 하나를 구간 @p range 안에서 몇 토막(스레드)으로 나눠 칠할지입니다.
         * @details 삼각형이 덮는 칸 수는 CPU 가 모른다(정점을 읽지 않는다). 상자에서 잡은 줄 수를 √삼각형 수로 나눈다 — 면을 고르게 나눈 메시에서 삼각형 하나가 덮는 줄 수다. 바닥판처럼
         *          삼각형 둘이 격자를 가로지르면 줄마다 나눠 스레드 하나가 칸 기둥 128² 개를 혼자 도는 일이 없고, 촘촘한 메시는 1 이라 스레드가 늘지 않는다.
         *          shortcut: 촘촘한 메시에 섞인 큰 삼각형 하나는 나누지 않는다, 그런 메시가 프레임을 막으면 GPU 가 토막 목록을 내고 간접 디스패치한다.
         */
        [[nodiscard]] static uint32 computeSliceCount( const SceneVoxelGrid& grid, const SceneVoxelGrid::CellRange& range, const AABB& box, uint32 triangleCount );
        /**
         * @brief 격자들을 칠할 일을 @p outPlan 에 짭니다 — 다시 칠할 구간마다 칸을 지우고, 구간에 닿는 메시를 구간 안만 칠한다. 행 배치는 `scene_voxelize.hlsl` 머리 주석이다.
         * @param outPlan 앞 내용을 지우고 채운다(저장소는 다시 쓴다). 장면이 그대로인 프레임(@p listTarget 이 빔)은 비운 채로 둔다 — `isEmpty` 가 참이다.
         */
        static void planVoxelize( const vector<SceneVoxelizeTarget>& listTarget, SceneVoxelizePlan& outPlan );
    };
} // namespace sw
