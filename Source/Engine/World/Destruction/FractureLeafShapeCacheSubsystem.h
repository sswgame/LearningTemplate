/**
 * @file FractureLeafShapeCacheSubsystem.h
 * @brief 파괴 잎 셰이프(조각의 볼록 껍질)를 에셋 · 배율 · 껍질 축소 · 재질이 같은 파괴물끼리 나눠 쓰는 표입니다.
 * @details 같은 벽 수백 장이 한 에셋을 쓰면 잎 셰이프도 한 벌이다 — 파괴물마다 따로 지으면 짓는 시간과 메모리가 파괴물 수에 비례한다. 언리얼 `UBodySetup` 이 볼록 껍질을
 *          에셋에 하나만 들고 바디가 나눠 쓰는 것, 유니티 `MeshCollider` 가 구운 메시를 나눠 쓰는 것과 같다. 물리 씬의 셰이프 핸들은 씬의 것이라 표는 씬마다 하나다(씬 서브시스템).
 *          소유는 나눠 받은 파괴물에 있다 — 마지막 파괴물이 놓으면 묶음이 셰이프를 지운다. 이미 선 바디는 백엔드가 참조를 세므로 그대로 산다.
 *          게임 스레드의 물리 프레임(`FixedStepGroup::FrameBegin`)에서만 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/WeakInternTable.h"
#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/World/Physics/IPhysicsSceneFwd.h"
#include "Engine/World/Physics/PhysicsBodyType.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class FrameTimeBudget;
    class GameObjectManager;
    struct FractureAsset;
    struct PhysicsShapeDesc2D;

    /**
     * @class FractureLeafShapeCacheSubsystem
     * @brief 씬 하나의 잎 셰이프 묶음 표입니다. 규칙은 파일 머리말을 보세요.
     */
    REFLECT( DevReflect )
    class SW_API FractureLeafShapeCacheSubsystem final : public ISceneSubsystem
    {
    public:
        /**
         * @class Manager
         * @brief 에셋 하나의 잎 셰이프 한 벌입니다. 셰이프는 처음 쓰는 자리나 미리 짓기(`warm`)에서 하나씩 만들고, 묶음이 사라질 때 모두 지웁니다.
         * @details 3D 볼록 껍질은 짓는 값이 커서(잎마다 수십 us) 미리 짓기가 워커에 맡겨 굽고(`HullJob`), 게임 스레드는 구운 것을 되살려 물리 씬에 올리기만 한다.
         */
        class SW_API Manager
        {
        public:
            /** @brief 잎 껍질 점을 오브젝트 원점 기준으로 만듭니다. (무게 중심 + 축소한 껍질) × 배율입니다. */
            static void makeLeafHull( const FractureAsset& asset, uint32 leaf, float32 scale, float32 shrink, vector<float3>& outListPoint );
            /** @brief `makeLeafHull` 점의 XY 볼록 다각형 셰이프입니다(2D 씬). 점이 `PhysicsShapeDesc2D::kMaxPolygonPointCount` 를 넘으면 줄입니다. */
            static PhysicsShapeDesc2D makeLeafPolygon( const FractureAsset& asset, uint32 leaf, float32 scale, float32 shrink );

            Manager( IPhysicsScene3D& scene, shared_ptr<const FractureAsset> asset, float32 scale, float32 shrink, const hashed_string& material );
            Manager( IPhysicsScene2D& scene, shared_ptr<const FractureAsset> asset, float32 scale, float32 shrink, const hashed_string& material );
            ~Manager();

            Manager( const Manager& )            = delete;
            Manager& operator=( const Manager& ) = delete;

            /** @brief 잎 @p leaf 의 셰이프입니다. 없으면 만듭니다. 물리가 거절한 껍질이면 무효 핸들입니다(물리가 오류를 남긴다). */
            PhysicsShapeHandle getOrCreateShape( uint32 leaf );
            /**
             * @brief 아직 없는 잎 셰이프를 잎 순서대로 만듭니다. 이미 있는 잎(먼저 깨져 만든 것)은 건너뜁니다.
             * @param budget 하나를 만든 뒤 이 예산이 다 찼으면 멈춥니다. 3D 껍질을 워커가 굽는 동안은 만들지 않고 돌아갑니다. 무제한(결정적 실행 포함)이면 기다려서라도 끝까지 만듭니다. 쓴 시간은 부르는 쪽이 잰다.
             * @return 이번에 만든 수입니다.
             */
            uint32 warm( const FrameTimeBudget& budget );

            /** @brief 아직 만들지 않은 잎 셰이프 수입니다. */
            uint32 getPendingCount() const { return _pendingCount; }
            /** @brief 미리 짓기가 더 할 일이 없으면 true 입니다. 물리가 거절한 잎은 다시 짓지 않으므로 `getPendingCount` 가 남아도 true 입니다. */
            bool isWarmFinished() const { return _pendingCount == 0 || _nextWarmLeaf >= static_cast<uint32>( _listShape.size() ); }
            /** @brief 이 묶음의 재질 이름입니다. */
            const hashed_string& getMaterial() const { return _material; }

        private:
            struct HullJob; ///< 잎 껍질을 모두 굽는 워커 일. 정의는 FractureLeafShapeCacheSubsystem.cpp

            Manager( IPhysicsScene3D* pScene3D, IPhysicsScene2D* pScene2D, shared_ptr<const FractureAsset> asset, float32 scale, float32 shrink, const hashed_string& material );

        private:
            IPhysicsScene3D*                _pScene3D; ///< 둘 중 하나만 있다
            IPhysicsScene2D*                _pScene2D;
            shared_ptr<const FractureAsset> _asset;
            unique_ptr<HullJob>             _hullJob;   ///< 미리 짓기가 처음 부를 때 넘긴다(3D 만)
            vector<PhysicsShapeHandle>      _listShape; ///< 잎마다 하나다
            hashed_string                   _material;
            float32                         _scale;
            float32                         _shrink;
            uint32                          _pendingCount;
            uint32                          _nextWarmLeaf; ///< 다음에 미리 만들 잎이다. 앞쪽 잎은 이미 시도했다.
        };

        REFLECT_BODY( DevReflect );
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::derived(); ///< 키에 싣지 않는다: 파편 셰이프 캐시라 쓸 때 다시 짓는다.
        /** @brief 씬 서브시스템 등록 줄입니다(`SW_SCENE_SUBSYSTEM` 가 정의한다). */
        static const SceneSubsystemRegistration& getSceneSubsystemRegistration();
        SW_SUBSYSTEM_NAME( "FractureLeafShapeCacheSubsystem", MemoryTag::Physics );

        explicit FractureLeafShapeCacheSubsystem( GameObjectManager& manager );
        ~FractureLeafShapeCacheSubsystem() override = default;

        FractureLeafShapeCacheSubsystem( const FractureLeafShapeCacheSubsystem& )            = delete;
        FractureLeafShapeCacheSubsystem& operator=( const FractureLeafShapeCacheSubsystem& ) = delete;

        /** @brief 표를 비웁니다. 쥔 파괴물의 묶음은 그대로 살고 놓을 때 사라집니다. */
        void onSceneCleared() override { _table.clear(); }

        /**
         * @brief 그 조건의 묶음을 나눠 받습니다. 처음이면 만듭니다(셰이프는 아직 없다). 받은 쪽은 물리 씬보다 먼저 놓습니다.
         * @param scene `IPhysicsScene3D` 나 `IPhysicsScene2D`(묶음 생성자가 이 둘만 받는다)
         */
        template <typename TScene>
        shared_ptr<Manager> getOrCreate( TScene& scene, const shared_ptr<const FractureAsset>& asset, float32 scale, float32 shrink, const hashed_string& material )
        {
            return _table.getOrCreate( Key{ &scene, asset.get(), material, scale, shrink }, [&]( const Key& )
            { return sw::make_shared<Manager>( scene, asset, scale, shrink, material ); } );
        }

    public:
        /** @brief 묶음의 조건입니다. 에셋은 묶음이 쥐고 있어 주소가 다른 에셋에 다시 쓰이지 않는다(새로 읽은 에셋은 다른 주소 = 다른 묶음). */
        struct Key
        {
            const void*          _pScene;
            const FractureAsset* _pAsset;
            hashed_string        _material;
            float32              _scale;
            float32              _shrink;

            bool operator==( const Key& other ) const
            {
                return _pScene == other._pScene && _pAsset == other._pAsset && _material == other._material && _scale == other._scale && _shrink == other._shrink;
            }
            /** @brief 표의 키 해시입니다(`DefaultHash` 가 부른다). */
            size_t computeHash() const;
        };

    private:
        PROPERTY( NoSave )
        WeakInternTable<Key, Manager> _table;
    };
} // namespace sw
