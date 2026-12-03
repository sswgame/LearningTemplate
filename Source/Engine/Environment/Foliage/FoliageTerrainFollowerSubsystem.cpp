/**
 * @file FoliageTerrainFollowerSubsystem.cpp
 * @brief 씬 하나의 폴리지가 아래 지형의 편집을 따라가게 합니다(씬 서브시스템). 컴포넌트 틱이 아니라 씬 프레임 단계라서 편집 모드(플레이 전)에서도 돈다.
 * @details 예전에는 `FoliageComponent::onTick` 이 지형 세대를 살폈다 - 편집 모드는 컴포넌트 틱이 돌지 않아 지형을 칠해도 폴리지가 낡은 채 남았고,
 *          시나리오 골든이 그 낡은 그림을 정답으로 담았다. 언리얼의 폴리지가 랜드스케이프 편집을 에디터에서 바로 따라가는 것과 같은 자리다.
 */
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Hash/Hash.h"

#include "Engine/Environment/Foliage/FoliageComponent.h"
#include "Engine/Environment/Terrain/TerrainComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/Scene/SceneSubsystem.h"

namespace sw
{
    /** @class FoliageTerrainFollowerSubsystem @brief 폴리지마다 지형 편집이 가라앉았는지, 메시를 다시 읽어 임포스터가 낡았는지 보고 다시 계산을 부르는 씬 서브시스템입니다. */
    class FoliageTerrainFollowerSubsystem final : public ISceneSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 폴리지 배치 · 임포스터를 지형에 맞추는 그리기 일이다.
        /** @brief 씬 서브시스템 등록 줄입니다(`SW_SCENE_SUBSYSTEM` 가 정의한다). */
        static const SceneSubsystemRegistration& getSceneSubsystemRegistration();
        static constexpr const utf8*             kSubsystemName = "FoliageTerrainFollowerSubsystem";
        const utf8*                              getSubsystemName() const override { return kSubsystemName; }

        explicit FoliageTerrainFollowerSubsystem( GameObjectManager& manager );
        ~FoliageTerrainFollowerSubsystem() override                                          = default;
        FoliageTerrainFollowerSubsystem( const FoliageTerrainFollowerSubsystem& )            = delete;
        FoliageTerrainFollowerSubsystem& operator=( const FoliageTerrainFollowerSubsystem& ) = delete;

        void update( float32 deltaTime ) override;
        void onSceneCleared() override {}

    private:
        /** @brief 씬 지형들의 (주소, 높이장 세대, 스플랫 세대) 를 접은 값입니다. 지형이 생기거나 사라지거나 편집되면 바뀐다. 지형은 씬에 몇 개뿐이라 프레임마다 접어도 싸다. */
        uint64 computeTerrainSignature() const;

    private:
        GameObjectManager&        _manager;
        vector<FoliageComponent*> _listReady;         ///< 이번 프레임에 다시 계산할 폴리지(재사용 — 프레임마다 할당하지 않는다)
        vector<FoliageComponent*> _listStaleImpostor; ///< 임포스터가 낡아 통째로 다시 지을 폴리지(재사용)
        uint64                    _terrainSignature;
        size_t                    _foliageCount;
        uint8                     _bFollowing : 1; ///< 지형 편집을 따라가는 폴리지가 남았다(가라앉기를 세는 중이거나 아직 낡았다)
    };

    SW_SCENE_SUBSYSTEM( FoliageTerrainFollowerSubsystem, FlushEnd, SceneFrameAccess::make( SceneDataKindSet{}, SceneDataKindSet{}, SceneDataKindSet{ SceneDataKind::Structure, SceneDataKind::Transform } ) )

    FoliageTerrainFollowerSubsystem::FoliageTerrainFollowerSubsystem( GameObjectManager& manager )
        : _manager{ manager }
        , _listReady{}
        , _listStaleImpostor{}
        , _terrainSignature{}
        , _foliageCount{}
        , _bFollowing{ SW_FALSE }
    {
    }

    uint64 FoliageTerrainFollowerSubsystem::computeTerrainSignature() const
    {
        uint64 signature{};
        for ( const TerrainComponent* pTerrain : _manager.getComponentRegistry().getAll<TerrainComponent>() )
        {
            signature = Hash::compute<HashAlgorithm::Local>( signature, pTerrain, pTerrain->getHeightfieldGeneration(), pTerrain->getSplatRevision() );
        }
        return signature;
    }

    void FoliageTerrainFollowerSubsystem::update( float32 /*deltaTime*/ )
    {
        // 지형 편집은 변경 알림으로 받는다 — 지형 세대를 접은 값이 바뀌었거나 폴리지가 들고 났을 때만 폴리지마다 아래 지형을 찾는다.
        // 프레임마다 폴리지마다 지형을 찾아 세대를 견주지 않는다(언리얼 폴리지도 랜드스케이프 편집 알림을 받아 다시 놓는다).
        const auto   listFoliage = _manager.getComponentRegistry().getAll<FoliageComponent>();
        const uint64 signature   = computeTerrainSignature();
        const bool   bChanged    = signature != _terrainSignature || listFoliage.size() != _foliageCount;
        _terrainSignature        = signature;
        _foliageCount            = listFoliage.size();
        const bool bFollow       = _bFollowing == SW_TRUE || bChanged;
        bool       bStillFollow  = false;
        // 순회 안에서는 레지스트리를 바꾸지 않는다(`forEachComponentOfType` 의 공유 잠금) - 차례가 온 것을 모은 뒤 밖에서 다시 계산한다.
        // 메시를 다시 읽어 임포스터 서술이 바뀐 폴리지는 통째로 다시 짓는다(지형 편집 몫도 함께 따라간다).
        _listReady.clear();
        _listStaleImpostor.clear();
        for ( FoliageComponent* pFoliage : listFoliage )
        {
            if ( pFoliage->isPendingDestroy() )
                continue;
            if ( pFoliage->hasStaleImpostor() )
            {
                _listStaleImpostor.push_back( pFoliage );
                continue;
            }
            if ( bFollow == false )
                continue;
            if ( pFoliage->followTerrainEdits( _manager ) )
            {
                _listReady.push_back( pFoliage );
                bStillFollow = true; // 다시 계산이 따라잡았는지 다음 프레임에 한 번 더 본다
            }
            else if ( pFoliage->isBehindTerrainEdits() )
            {
                bStillFollow = true; // 가라앉기를 세는 중이다
            }
        }
        _bFollowing = bStillFollow ? SW_TRUE : SW_FALSE;
        for ( FoliageComponent* pFoliage : _listStaleImpostor )
        {
            pFoliage->rebuildFoliage();
        }
        for ( FoliageComponent* pFoliage : _listReady )
        {
            pFoliage->refreshFromTerrainEdits();
        }
    }
} // namespace sw
