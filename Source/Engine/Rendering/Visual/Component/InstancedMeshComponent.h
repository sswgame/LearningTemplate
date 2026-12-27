/**
 * @file InstancedMeshComponent.h
 * @brief 같은 메시 · 머티리얼의 인스턴스 여럿을 한 배치로 그리는 씬 컴포넌트입니다(언리얼 `UInstancedStaticMeshComponent` 자리).
 * @details 인스턴스 자리는 이 컴포넌트에 상대적인 TRS 목록이다(`_listInstance`). 배치는 `MeshInstanceBatch` 하나이고 `PrimitiveRegistry` 에 등록되어 메시 컴포넌트와 같은 길로 모인다.
 *          쿠커가 Packed Level 을 구울 때 씬 인스턴스의 정적 메시 씬 오브젝트를 이 컴포넌트로 묶는다(`SceneCooker::packStaticMeshes`) — 에디터는 원본 씬 오브젝트를 편집한다.
 *          그리기만 묶는다: 충돌 · 상호작용이 필요한 씬 오브젝트(다른 컴포넌트를 가진 것)는 묶이지 않는다.
 *          셀 나누기의 HLOD 대리(`SceneCellSplitter`)는 드물게 놓인 정적 메시를 머티리얼마다 부품(`_listPart`)으로 적는다. 부품이 있으면 `_meshID` 대신 부품들의 가장 낮은 LOD 를
 *          합친 메시 하나를 그린다(언리얼 HLOD 레이어 `MeshMerge` · 유니티 `StaticBatchingUtility.Combine`). 쿠킹본은 쿠커가 같은 부품을 메시 파일 하나로 굽고 부품 칸을 지워
 *          그 구간을 그리게 바꾼다(`SceneHLODMeshCooker`). 부품 칸은 쿠킹 쪽만 쓴다(소스 씬에서는 비어 있다).
 */
#pragma once
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class Material;
    class MeshInstanceBatch;
    class PrimitiveRegistry;

    /** @brief 인스턴스 하나의 자리입니다(컴포넌트 공간 — 위치 · 오일러 회전(라디안, `SceneComponent` 와 같은 규칙) · 스케일). */
    REFLECT()
    struct SW_API InstancedMeshTransform
    {
        REFLECT_BODY();

        PROPERTY( Units = m )
        float3 _position{};
        PROPERTY( Units = rad )
        float3 _rotation{};
        PROPERTY()
        float3 _scale{ 1.0f, 1.0f, 1.0f };
    };

    /** @brief 합칠 메시 하나의 자리입니다(배치 인스턴스 자리에 상대적인 위치 · 오일러 회전(라디안) · 스케일). */
    REFLECT()
    struct SW_API HLODMeshPart
    {
        REFLECT_BODY();

        PROPERTY()
        AssetRef<MeshAssetFormat> _meshID;
        PROPERTY()
        hashed_string _sectionName{};
        PROPERTY( Units = m )
        float3 _position{};
        PROPERTY( Units = rad )
        float3 _rotation{};
        PROPERTY()
        float3 _scale{ 1.0f, 1.0f, 1.0f };
    };

    /**
     * @class InstancedMeshComponent
     * @brief 파일 머리말 참고.
     */
    REFLECT( Category = "Rendering 3D", DisplayName = "Instanced Mesh Component", Tooltip = "Draws many copies of one mesh in a single batch (packed level instances)", Meta = "Icon=Cube" )
    class SW_API InstancedMeshComponent final : public SceneComponent
    {
    public:
        REFLECT_BODY();

        explicit InstancedMeshComponent( GameObject& owner );
        ~InstancedMeshComponent() override;

        /** @brief 읽은 값으로 배치를 다시 짓습니다(워커에서 불리면 틱 뒤로 미룬다). */
        void onPostLoad() override;
        /** @brief 배치에 들어가는 칸(`isBatchProperty`)이 바뀌면 배치를 다시 짓습니다. 트랜스폼 같은 기반 칸은 `onWorldTransformUpdated` 가 항목 행렬만 다시 쓴다. */
        void onPropertyChanged( PropertyName propertyName ) override;
        /**
         * @brief @p propertyName 이 이 형식이 밝힌 칸이면 true 입니다. 그 칸들(메시 · 머티리얼 · 구간 · 인스턴스 · 렌더 플래그 · 합칠 부품)이 배치를 정한다.
         * @details 리플렉션 등록으로 가른다. 칸을 더해도 목록을 따로 고치지 않는다.
         */
        [[nodiscard]] bool isBatchProperty( PropertyName propertyName ) const;
        /** @brief 컴포넌트가 움직이면(앵커 이동 · 원점 이동) 항목의 월드 행렬을 다시 씁니다. */
        void onWorldTransformUpdated() override;

        /** @brief 메시 · 머티리얼 · 구간 · 인스턴스를 한 번에 정합니다(쿠커가 묶을 때). 등록되어 있으면 배치를 다시 짓습니다. */
        void setInstances( string_view meshID, string_view materialPath, hashed_string sectionName, vector<InstancedMeshTransform> listInstance );
        /** @brief 인스턴스 자리만 바꿉니다(매 프레임 흐르는 체인). 개수가 같으면 배치를 두고 항목 행렬만 다시 쓰고, 다르면 다시 짓습니다(유니티 `RenderMeshInstanced` 자리). */
        void moveInstances( vector<InstancedMeshTransform> listInstance );
        /**
         * @brief 인스턴스 자리를 바꾸되 수를 늘 @p capacity 로 맞춥니다 — 모자란 칸은 크기 0 으로 숨기고, 넘는 것은 버린다.
         * @details 프레임마다 수가 달라지는 것(적 · 보석 · 예고 장판)을 `moveInstances` 에 그대로 넘기면 수가 바뀔 때마다 배치를 다시 짓는다. 같은 수를 내면 항목 행렬만 다시 쓴다.
         */
        void moveInstancesPadded( vector<InstancedMeshTransform> listInstance, size_t capacity );
        /** @brief 인스턴스 모두의 패스 · 레이어 값입니다(메시 컴포넌트와 같은 형식). 편집하면 배치를 다시 짓는다(`onPropertyChanged`). */
        const PrimitiveRenderFlags& getRenderFlags() const { return _renderFlags; }
        /** @brief 인스턴스 목록입니다. */
        const vector<InstancedMeshTransform>& getInstances() const { return _listInstance; }
        /** @brief 저장되는 메시 id 입니다(내장 도형 이름 또는 `.mesh` 경로). */
        const string& getMeshID() const { return _meshID.path(); }
        /** @brief 저장되는 머티리얼 경로입니다(비면 씬 기본). */
        const string& getMaterialPath() const { return _materialPath.path(); }
        /** @brief 그릴 메시 구간입니다(비면 메시 전체). */
        hashed_string getSectionName() const { return _sectionName; }
        /** @brief 합칠 부품입니다(셀 나누기가 쓴 HLOD 대리). 비었으면 `_meshID` 하나를 그린다. */
        const vector<HLODMeshPart>& getParts() const { return _listPart; }
        /** @brief 부품을 합친 메시를 그리는 HLOD 대리이면 true 입니다. */
        bool isMerged() const { return _listPart.empty() == false; }
        /**
         * @brief 부품 @p part 의 메시 @p mesh 가운데 가장 낮은 LOD(구간이 있으면 그 구간)를 부품 자리로 옮겨 @p inoutListVertex · @p inoutListIndex 끝에 더합니다.
         * @details 거울 스케일(행렬식이 음수)은 감김을 뒤집는다. 탄젠트는 채우지 않는다 — 합친 메시를 세울 때 다시 구한다(`Mesh::setGeometry`).
         * @return 구간 이름이 메시에 없거나 CPU 정점이 없으면 false 이고 더하지 않습니다.
         */
        [[nodiscard]] static bool appendPart( const HLODMeshPart& part, const Mesh& mesh, vector<MeshVertex>& inoutListVertex, vector<uint32>& inoutListIndex );

        /** @brief 모든 인스턴스를 덮는 월드 상자입니다(메시를 그 자리에서 읽어 잰다). */
        bool tryComputeStreamingBounds( AABB& outBox ) const override;
        void collectDrawnTransforms( vector<float4x4>& inoutListWorld ) const override;

        /** @brief 인스턴스 자리 @p transform 의 컴포넌트 공간 행렬입니다(스케일 → 회전 → 이동, 행 벡터). */
        [[nodiscard]] static float4x4 makeLocalMatrix( const InstancedMeshTransform& transform );

    protected:
        /** @brief 레지스트리를 잡고 배치를 짓습니다(메시가 읽히는 중이면 도착한 뒤). */
        void onRegister( GameObjectManager& manager ) override;
        /** @brief 배치 · 머티리얼을 놓습니다. */
        void onUnregister( GameObjectManager& manager ) override;
        /** @brief 소유 오브젝트를 켜고 끄면 항목을 더티로 표시합니다(빌더가 다시 확인한다). */
        void onOwnerActiveInHierarchyChanged() override;

    private:
        /** @brief 배치가 그릴 메시를 @p outMesh 에 얻습니다. 부품이 있으면 부품들을 합친 메시(`acquireMergedMesh`), 없으면 `_meshID` 하나입니다. */
        [[nodiscard]] AsyncLoadState acquireMesh( shared_ptr<Mesh>& outMesh );
        /** @brief 부품 메시가 다 왔으면 가장 낮은 LOD 들을 합친 메시를 @p outMesh 에 얻습니다(언리얼 MeshMerge 의 `LowestDetailLOD` — 대리는 로딩 반경 밖에서만 보인다). */
        [[nodiscard]] AsyncLoadState acquireMergedMesh( shared_ptr<Mesh>& outMesh );
        /** @brief `acquireMesh` 가 건 읽기가 아직 끝나지 않았으면 true 입니다. */
        bool isMeshPending() const;
        /** @brief 배치를 놓고 다시 짓습니다. 메시가 읽히는 중이면 도착을 기다린다(`updateMeshLoadCompletion`). */
        void rebuildBatch();
        /** @brief 배치 · 잡은 머티리얼을 놓습니다. */
        void releaseBatch();
        /** @brief 항목마다 월드 행렬(인스턴스 행렬 × 컴포넌트 월드)을 씁니다. */
        void writeEntryWorlds();
        /** @brief 씬 프레임의 도착 단계가 부릅니다 — 메시가 오면 배치를 짓고 기다리기를 끝냅니다. */
        static bool updateMeshLoadCompletion( Component& component, GameSeconds deltaTime );

    private:
        PROPERTY( Category = "Rendering", DisplayName = "Mesh Asset", Tooltip = "Mesh asset path or built-in shape name" )
        AssetRef<MeshAssetFormat> _meshID;
        PROPERTY( Category = "Rendering", DisplayName = "Material", Tooltip = "Material asset; empty uses the scene default" )
        AssetRef<Material> _materialPath;
        PROPERTY( Category = "Rendering", DisplayName = "Section", Tooltip = "Mesh section to draw; empty draws the whole mesh" )
        hashed_string _sectionName{};
        PROPERTY( Category = "Rendering", DisplayName = "Instances", Tooltip = "Placement of each copy relative to this component" )
        vector<InstancedMeshTransform> _listInstance{};
        PROPERTY( Category = "Rendering", DisplayName = "Render Flags", Tooltip = "Shadow, main pass and capture visibility, render layers and lighting channels of every instance" )
        PrimitiveRenderFlags _renderFlags{};
        PROPERTY( ReadOnly, Category = "Cook", DisplayName = "Merged Parts", Tooltip = "Meshes merged into the one this component draws (written by the scene cell split, empty in source scenes)" )
        vector<HLODMeshPart> _listPart{};

        MaterialCache::Handle _materialHandle; ///< 배치가 그리는 머티리얼. 배치보다 먼저 선언해 배치가 먼저 사라진다
        PROPERTY( Transient )
        unique_ptr<MeshInstanceBatch> _pBatch;
        MeshHandle                    _meshLoad; ///< 읽는 중인 메시(`.mesh` 경로일 때)
        PROPERTY( Transient )
        vector<MeshHandle> _listPartLoad;       ///< 읽는 중인 부품 메시(합친 뒤 놓는다)
        PrimitiveRegistry* _pPrimitiveRegistry; ///< 등록된 동안의 레지스트리(빌림)
    };
} // namespace sw
