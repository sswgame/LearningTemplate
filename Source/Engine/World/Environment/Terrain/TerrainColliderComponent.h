/**
 * @file TerrainColliderComponent.h
 * @brief 같은 오브젝트의 지형(`TerrainComponent`)을 정적 물리 바디로 만듭니다. 유니티의 TerrainCollider, 언리얼 랜드스케이프의 충돌 컴포넌트에 해당합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Physics/Component/PhysicsComponent.h"
#include "Engine/World/Physics/IPhysicsSceneFwd.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct PhysicsShapeDesc3D;
    struct TerrainChunkLayout;

    class TerrainHeightfield;
    class ValidationContext;

    /**
     * @class TerrainColliderComponent
     * @brief 같은 오브젝트의 `TerrainComponent` 높이장을 렌더 청크마다 정적 바디 하나로 만듭니다(언리얼 랜드스케이프의 컴포넌트별 충돌과 같다).
     * @details 물리 프레임마다 청크 세대(`TerrainComponent::getChunkGenerations`)를 비교해 바뀐 청크의 셰이프만 다시 짓는다(바디는 두고 `setBodySharedShape`, 그 위에 놓인 쌍에 끝 → 시작이 나지 않는다, 감사 S-4) — `writeHeights` 로 작은 사각형을 쓰면
     *          그 사각형이 닿는 청크 몇 개만, `reloadTerrain` 이면 모두. 지형 전체를 한 바디로 두면 쓸 때마다 N² 점 메시 전체를 다시 짓는다
     *          (257² 에서 약 80 배).
     *          **짓는 곳.** 바뀐 청크의 삼각 메시는 백그라운드 워커가 굽고(`MeshCollisionAsset::makeTriangleMesh`), 다 구운 물리 프레임이 건다 — 그때까지 바디는 옛 셰이프다
     *          (언리얼 랜드스케이프의 비동기 충돌 쿠킹). 지킬 옛 셰이프가 없는 청크(처음 · 다시 켬 · 속성 변경 뒤)와 결정적 실행은 그 물리 프레임에 워커에 나눠 굽고 기다려
     *          물체가 충돌 없는 땅을 지나 떨어지지 않는다.
     *          **거는 곳.** 구운 묶음은 프레임 예산만큼씩 물리 셰이프로 준비하고, 다 준비된 프레임에 묶음 전체를 한꺼번에 건다 — 그때까지 모든 청크가 옛 셰이프라 이웃 청크의 경계가 어긋나지 않는다.
     *          바디는 플레이 중에만 있고(다른 물리 컴포넌트와 같다), 높이장 원점에 회전 없이 놓인다(지형이 오너의 회전과 크기를 보지 않는 것과 같다).
     *          충돌 레이어와 재질은 이 컴포넌트의 속성이다. 지형이 없거나 비었으면 바디를 만들지 않는다.
     */
    REFLECT( Category = "Environment", DisplayName = "Terrain Collider", Tooltip = "Static physics collision built from the terrain on the same object" )
    class SW_API TerrainColliderComponent : public PhysicsComponent
    {
    public:
        REFLECT_BODY();

        explicit TerrainColliderComponent( GameObject& owner );
        ~TerrainColliderComponent() override; ///< .cpp 에 둔다 — 굽는 중이면 기다린다(`CollisionBuild`)

    protected:
        /** @brief 쓰는 고정 스텝 그룹마다 메서드를 등록합니다(`registerFixedStep`). */
        void onRegister( GameObjectManager& manager ) override;
        void onPhysicsFrameBegin( const FixedStepContext& context );
        void releasePhysics( ScenePhysicsSubsystem& physics ) override;
        /** @brief 청크마다 정적 바디 서술자 하나를 냅니다(`onPhysicsFrameBegin` 과 같은 메시 · 레이어 · 재질, 모두 구멍인 청크는 뺀다). */
        void appendStaticBodies3D( const ScenePhysicsSubsystem& physics, vector<PhysicsBodyDesc3D>& outListBody ) const override;

    private:
        struct ChunkGeometry;  ///< 게임 스레드가 높이장에서 베낀 청크의 높이 · 구멍(TerrainColliderComponent.cpp)
        struct ChunkShape;     ///< 구운 청크 셰이프
        struct CollisionBuild; ///< 프레임을 넘겨 굽는 청크 셰이프

        /** @brief 청크 바디의 공통 서술자입니다(높이장 원점, 회전 없음, 정적, 레이어 @p layer(`_layer` 를 푼 번호) · 이 컴포넌트의 재질). 셰이프 칸 하나는 부르는 쪽이 채운다. */
        PhysicsBodyDesc3D makeChunkBodyDesc( uint8 layer, const float3& origin ) const;
        /**
         * @brief 거둔 묶음을 프레임 예산(`GameObjectManager::makeStartPieceBudget`)만큼 물리 셰이프로 준비하고, 다 준비됐으면 한꺼번에 바디에 건 뒤 true 입니다. 덜 됐으면 false 이고 다음 물리 프레임이 잇습니다.
         * @param listGeneration 지형의 지금 청크 세대. 이미 이 세대로 지은 청크는 묶음의 옛 결과로 덮지 않는다.
         */
        bool tryApplyBuild( IPhysicsScene3D& scene, PhysicsBodyDesc3D& desc, const vector<uint32>& listGeneration, bool& outFailed );
        /** @brief 구운 청크 @p shape 를 물리 셰이프로 되살립니다. 모두 구멍이거나 지을 수 없으면(오류를 남긴다) 무효 핸들입니다. 부른 쪽이 건 뒤 지웁니다. */
        PhysicsShapeHandle prepareChunkShape( IPhysicsScene3D& scene, PhysicsBodyDesc3D& desc, const ChunkShape& shape ) const;
        /** @brief 준비한 셰이프 @p prepared 를 그 청크 바디에 겁니다(바디가 있으면 셰이프만 간다). 바디를 만들지 못하면 @p outFailed 를 세우고 다음 물리 프레임이 다시 굽습니다. */
        void applyChunkShape( IPhysicsScene3D& scene, PhysicsBodyDesc3D& desc, const ChunkShape& shape, PhysicsShapeHandle prepared, bool& outFailed );

    private:
        PROPERTY( DefaultName, Category = "Collision", DisplayName = "Collision Profile", Tooltip = "Collision profile name from the physics settings (object channel and responses)", NameSource = CollisionProfile )
        hashed_string _layer{ "Default" };
        PROPERTY( Category = "Collision", Tooltip = "Physics material name (empty: the physics settings' _defaultMaterial)", NameSource = PhysicsMaterial )
        hashed_string _material{};

        PROPERTY( NoSave )
        vector<PhysicsBodyHandle> _listBody; ///< 청크마다 바디 하나(모두 구멍인 청크는 무효 핸들)
        PROPERTY( NoSave )
        vector<uint32> _listBuiltGeneration; ///< 청크 바디에 건 셰이프의 청크 세대(`TerrainComponent::getChunkGenerations`). 0 이면 지킬 셰이프가 없다
        PROPERTY( NoSave )
        unique_ptr<CollisionBuild> _pBuild; ///< 워커가 굽는 청크 셰이프. 처음 넘길 때 만든다
        PROPERTY( NoSave )
        vector<uint32> _listTriangleCount; ///< 청크 바디의 삼각형 수
        PROPERTY( NoSave )
        uint32 _triangleCount;
        PROPERTY( NoSave )
        SW_DEV_MEMBER( DevCounter )
        _chunkBuildCount; ///< 바디를 만든(다시 만든) 청크 수의 누계(테스트가 개발 구성 칸으로 읽어 높이 쓰기가 닿은 청크만 다시 만드는지 본다)
    };
} // namespace sw
