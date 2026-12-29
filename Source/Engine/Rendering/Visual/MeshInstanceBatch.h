/**
 * @file MeshInstanceBatch.h
 * @brief 씬 컴포넌트 없이 같은 메시 · 머티리얼의 인스턴스 N 개를 드는 렌더 프리미티브입니다(언리얼 InstancedStaticMesh 의 자리).
 * @details 게임플레이 객체는 `GameObject` + `SceneComponent` 로 두고, 수천 개가 매 프레임 움직이는 것은 이 배치로 다룹니다.
 *          항목은 월드 행렬 하나와 바운드 · 시드뿐이라 플러시도 배치 쓰기도 지나지 않습니다. `PrimitiveRegistry` 에 항목마다
 *          프리미티브 번호로 등록되어 `GPUSceneBuilder` 가 메시 컴포넌트와 같은 경로로 모읍니다(부분 수집 · 배치 병합 ·
 *          더티 구간 · 투명 정렬 모두 그대로). 항목 수는 만들 때 정해집니다(언리얼 ISM 도 추가 · 제거가 재구성입니다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Rendering/Renderer/Interface/InstanceCustomData.h"
#include "Engine/Rendering/Renderer/Interface/InstanceSpriteFrame.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveComponent.h"

namespace sw
{
    class Component;
    class Material;
    class MaterialInstance;
    class Mesh;

    /**
     * @class MeshInstanceBatch
     * @brief 같은 메시 · 머티리얼의 인스턴스 N 개입니다. 항목의 렌더 값(월드 행렬 · 바운드 · 색)을 누가 쓰는지는 `ProcessorType` 로 정한다. `CPU` 는 CPU 가 쓰고 빌더가 올린다(기본).
     * @details `GPU` 배치는 항목 값이 GPU 의 인스턴스 버퍼에서만 산다 — 컴퓨트(GPU 메시 입자, `VFXGPUSimulation`)가 매 프레임 애니메이션 · 컬링 앞에
     *          그 항목들의 인스턴스 칸에 쓴다. CPU 쪽 항목은 만들 때의 자리표(크기 0 행렬, 바운드 0)로 고정되고 바꾸는 함수는 거절한다 — 그래서 빌더가
     *          그 항목을 더티로 볼 일이 없고, 배치 구성이 바뀌어 통째로 올릴 때 덮어쓴 자리표는 같은 프레임의 컴퓨트가 다시 쓴다(그리는 값은 늘 GPU 것이다).
     *          불투명 머티리얼만 받는다 — 투명 정렬은 CPU 의 행렬로 한다(`GPUTransparentSorter`).
     */
    class SW_API MeshInstanceBatch : public PrimitiveBatch
    {
    public:
        /** @brief 인스턴스 하나입니다. 렌더에 필요한 것만 듭니다. */
        struct Entry
        {
            float4x4            _world{ float4x4::Identity };
            float32             _localBoundsRadius{ 0.866f }; ///< `_world` 를 곱하기 전 원점 둘레 반지름(빌더가 최대 축 스케일을 곱한다). 기본은 단위 큐브
            uint32              _spinSeed{ 0 };               ///< GPU 회전 시드(0 이면 없음). instance_animation.hlsl 이 해시합니다
            InstanceSpriteFrame _sprite{};                    ///< 스프라이트 프레임 · 색(담기 전 — 빌더가 담는다, sprite_2d.hlsl 이 읽습니다). 기본은 텍스처 전체 · 흰색
            InstanceCustomData  _customData{};                ///< 항목마다의 사용자 값(머티리얼 셰이더의 `getCustomData`). 배치 키가 아닙니다
            uint8               _bVisible{ SW_TRUE };         ///< 이 항목만 숨깁니다. 숨긴 항목은 후보에서 빠집니다
        };

        /**
         * @brief 메시 하나 · 머티리얼 하나 · 항목 count 개로 만듭니다. 머티리얼이 nullptr 이면 씬 기본 머티리얼로 그려집니다.
         * @param pMaterial 소유하지 않습니다. MeshComponent 와 같은 규칙입니다(빌더가 스냅샷에 소유를 싣습니다).
         * @param writer    항목 값을 쓰는 쪽입니다. `GPU` 면 항목이 자리표(크기 0)로 시작하고 CPU 의 `set*` 을 거절합니다(`ProcessorType`).
         */
        MeshInstanceBatch( shared_ptr<Mesh> mesh, Material* pMaterial, shared_ptr<MaterialInstance> instance, uint32 count, ProcessorType writer );
        /** @brief 등록되어 있으면 레지스트리에서 빠집니다. */
        ~MeshInstanceBatch();

        MeshInstanceBatch( const MeshInstanceBatch& )            = delete;
        MeshInstanceBatch& operator=( const MeshInstanceBatch& ) = delete;

        /** @brief 항목 하나입니다. 빌더가 후보를 채울 때 읽습니다. */
        const Entry& getEntry( uint32 index ) const { return _listEntry[index]; }

        /** @brief 항목의 월드 행렬을 적고 더티로 표시합니다. 프레임마다 움직이는 자리라 비교하지 않습니다. */
        void setWorld( uint32 index, const float4x4& world );
        /** @brief 항목의 바운드 반지름(`_world` 를 곱하기 전 값)을 적고 더티로 표시합니다. */
        void setLocalBoundsRadius( uint32 index, float32 radius );
        /**
         * @brief 메시를 바꾸고 항목 모두를 더티로 표시합니다. 같은 메시면 아무것도 하지 않습니다.
         * @details 항목 수 · 머티리얼은 그대로이고 기하만 바뀌는 자리입니다(지형 청크의 LOD 교체). 이 배치를 가진 컴포넌트의 틱에서 불러도 됩니다.
         */
        void setMesh( shared_ptr<Mesh> mesh );
        /** @brief 항목의 GPU 회전 시드를 적고 더티로 표시합니다. */
        void setSpinSeed( uint32 index, uint32 seed );
        /**
         * @brief 항목의 스프라이트 프레임 · 색을 적습니다. 값이 그대로면 더티로 표시하지 않습니다.
         * @details 머티리얼 인스턴스가 아니라 항목에 싣습니다 — 항목마다 프레임 · 색이 달라도 배치는 하나입니다(`InstanceSpriteFrame`).
         */
        void setSprite( uint32 index, const InstanceSpriteFrame& sprite );
        /** @brief 항목의 사용자 값을 바꿉니다(`InstanceCustomData`). 항목마다 값이 달라도 배치는 하나입니다. */
        void setCustomData( uint32 index, const InstanceCustomData& customData );
        /**
         * @brief 항목 하나를 보이거나 숨깁니다. 값이 그대로면 아무것도 하지 않습니다.
         * @details 항목 수는 만들 때 정해지므로(언리얼 ISM 도 추가 · 제거가 재구성입니다) 쓰지 않는 자리는 숨깁니다 — 데미지 숫자의 남는 자릿수,
         *          길이가 0 인 HP 바 구간, 메시 입자의 죽은 칸(`VFXMeshSlotVisibility`)이 그렇습니다. 실릴지가 바뀌는 것은 그 칸 하나의 일이라 빌더가 부분 수집으로
         *          그 칸만 고칩니다(불투명은 배치 구성원만 고치고, 투명은 배치를 다시 나눕니다 — `GPUSceneBuilder::collectDirtyCandidatesInPlace`).
         */
        void setEntryVisible( uint32 index, bool bVisible );
        /** @brief 항목이 보이면 true 입니다(배치 전체의 `isVisible` 과 따로입니다). 범위 밖이면 false 입니다. */
        bool isEntryVisible( uint32 index ) const { return index < _listEntry.size() && _listEntry[index]._bVisible != SW_FALSE; }
        /** @brief 배치 전체를 보이거나 숨깁니다. 항목 모두가 더티가 됩니다. */
        void setVisible( bool bVisible );
        /** @brief 보이면 true 입니다. */
        bool isVisible() const { return _bVisible != SW_FALSE; }
        /**
         * @brief 항목 모두의 투명 정렬 키입니다(`MeshComponent::setSortKey` 와 같은 뜻 — 0 은 `Default` 레이어 · 순서 0). 바뀌면 항목 모두가 더티입니다.
         * @details 월드 공간 UI(HP 바 · 데미지 숫자)를 `WorldUI` 레이어에 두는 자리입니다 — 같은 Z 의 스프라이트보다 늘 위에 그려집니다.
         */
        void setSortKey( uint32 sortKey );
        /** @brief 항목 모두의 투명 정렬 키입니다. */
        uint32 getSortKey() const { return _sortKey; }
        /**
         * @brief 메시의 구간 하나만 그립니다(빈 이름이면 메시 전체). 바뀌면 항목 모두가 더티입니다.
         * @details 구간마다 머티리얼이 다른 메시(나무의 줄기 · 잎)를 구간마다 배치 하나로 그리는 자리다 — 언리얼 ISM/HISM 이 메시의 머티리얼 슬롯마다
         *          그리는 것과 같다. 이름으로 들고 빌더가 수집 때마다 메시에서 범위를 찾는다(`MeshComponent::tryGetDrawSection` 과 같은 규칙 — 메시가 제자리에서
         *          다시 읽혀도 범위가 낡지 않는다). 메시에 그 이름이 없으면 그리지 않는다. 구간 메시는 GPU LOD 그룹이 아니라(`MeshLODSubsystem::isGPUSelectable`) LOD 0 의 구간이다.
         */
        void setDrawSection( const hashed_string& sectionName );
        /** @brief 그릴 구간 이름입니다. 비면 메시 전체입니다. */
        const hashed_string& getDrawSection() const { return _sectionName; }

        /**
         * @brief 이 배치를 든 컴포넌트입니다. 그 컴포넌트가 꺼지면(자기 비트 · 소유 오브젝트의 계층 활성 — `Component::isActiveInHierarchy`) 빌더가 항목 모두를 뺍니다.
         * @details `MeshComponent` 와 같은 규칙입니다. 든 쪽은 활성이 바뀔 때 `markAllEntriesDirty` 를 불러야 합니다 — 부르지 않으면 부분 수집이 지난 프레임 후보를 쓴다.
         *          nullptr 이면(벤치처럼 컴포넌트 없이 쓰는 배치) 늘 그립니다. 소유하지 않습니다.
         *          @p renderFlags 는 든 컴포넌트의 패스 · 레이어 값입니다(메시 컴포넌트와 같은 형식). 주인과 함께 받아서 배치를 드는 컴포넌트가 빠뜨릴 수 없다.
         *          값이 바뀌면 항목 모두가 더티입니다. 든 쪽은 그 값을 바꿀 때 배치를 다시 짓거나 이 함수를 다시 부른다.
         */
        void setOwnerComponent( const Component* pOwnerComponent, const PrimitiveRenderFlags& renderFlags );
        /** @brief 이 배치를 든 컴포넌트입니다. 없으면 nullptr 입니다. */
        const Component* getOwnerComponent() const { return _pOwnerComponent; }
        /** @brief 항목 모두의 패스 · 레이어 값입니다. 주인이 없으면 기본값(모든 패스, 레이어 0, 조명 채널 0)입니다. */
        const PrimitiveRenderFlags& getRenderFlags() const { return _renderFlags; }
        /** @brief 항목 모두를 더티로 표시합니다 — 든 컴포넌트의 활성이 바뀌었을 때(실릴지가 바뀌므로 그 프레임은 전체 수집이 된다). */
        void markAllEntriesDirty();

        /** @brief 메시(원시 포인터)입니다. */
        Mesh* getRawMesh() const { return _mesh.get(); }
        /** @brief 메시(소유 포인터)입니다. */
        const shared_ptr<Mesh>& getMesh() const { return _mesh; }
        /** @brief 머티리얼입니다(소유하지 않음). nullptr 이면 씬 기본 머티리얼입니다. */
        Material* getMaterial() const { return _pMaterial; }
        /** @brief 머티리얼 인스턴스(원시 포인터)입니다. */
        MaterialInstance* getRawMaterialInstance() const { return _instance.get(); }
        /** @brief 머티리얼 인스턴스(소유 포인터)입니다. */
        const shared_ptr<MaterialInstance>& getMaterialInstance() const { return _instance; }
        /** @brief 항목 값을 쓰는 쪽입니다. */
        ProcessorType getInstanceWriter() const { return _writer; }

    private:
        /** @brief CPU 가 항목 값을 바꿀 수 있으면 true 입니다. GPU 배치에 쓰려 하면 어설션으로 멈춘다(부른 쪽의 결함이다). */
        [[nodiscard]] bool canAcceptCPUWrite() const;

    private:
        vector<Entry>                _listEntry;
        shared_ptr<Mesh>             _mesh;
        Material*                    _pMaterial;
        shared_ptr<MaterialInstance> _instance;
        hashed_string                _sectionName;     ///< 그릴 구간(빈 이름 = 메시 전체) — `setDrawSection`
        const Component*             _pOwnerComponent; ///< 든 컴포넌트(빌림). 꺼지면 빌더가 뺀다. nullptr 이면 늘 그린다
        PrimitiveRenderFlags         _renderFlags;     ///< 든 컴포넌트의 패스 · 레이어 값 — `setOwnerComponent`
        uint32                       _sortKey;         ///< 항목 모두의 투명 정렬 키(0 = 기본)
        ProcessorType                _writer;
        uint8                        _bVisible;
    };
} // namespace sw
