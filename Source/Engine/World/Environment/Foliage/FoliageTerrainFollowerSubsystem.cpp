/**
 * @file FoliageTerrainFollowerSubsystem.cpp
 * @brief 씬 하나의 폴리지가 아래 지형의 편집을 따라가게 합니다(씬 서브시스템). 컴포넌트 틱이 아니라 씬 프레임 단계라서 편집 모드(플레이 전)에서도 돈다.
 * @details 편집 모드는 컴포넌트 틱이 돌지 않으므로 컴포넌트 틱에 두면 지형을 칠해도 폴리지가 낡은 채 남는다. 언리얼의 폴리지가 랜드스케이프 편집을 에디터에서 바로 따라가는 것과 같은 자리다.
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Hash/Hash.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/World/Environment/Foliage/FoliageComponent.h"
#include "Engine/World/Environment/Terrain/TerrainComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw
{
    /** @class FoliageTerrainFollowerSubsystem @brief 폴리지마다 백그라운드로 넘긴 배치를 거두고, 지형 편집이 가라앉았는지, 메시를 다시 읽어 임포스터가 낡았는지 보고 다시 계산을 부르는 씬 서브시스템입니다. */
    class FoliageTerrainFollowerSubsystem final : public ISceneSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 폴리지 배치 · 임포스터를 지형에 맞추는 그리기 일이다.
        /** @brief 씬 서브시스템 등록 줄입니다(`SW_SCENE_SUBSYSTEM` 가 정의한다). */
        static const SceneSubsystemRegistration& getSceneSubsystemRegistration();
        SW_SUBSYSTEM_NAME( "FoliageTerrainFollowerSubsystem", MemoryTag::Scene );

        explicit FoliageTerrainFollowerSubsystem( GameObjectManager& manager );
        ~FoliageTerrainFollowerSubsystem() override                                          = default;
        FoliageTerrainFollowerSubsystem( const FoliageTerrainFollowerSubsystem& )            = delete;
        FoliageTerrainFollowerSubsystem& operator=( const FoliageTerrainFollowerSubsystem& ) = delete;

        void update( GameSeconds deltaTime ) override;
        /** @brief 지난 씬의 서명 · 폴리지 수 · 따라가기를 버립니다. 남기면 다음 씬이 같은 값으로 시작할 때 첫 맞추기를 놓친다. */
        void onSceneCleared() override;

    private:
        GameObjectManager&        _manager;
        vector<FoliageComponent*> _listBuilding;      ///< 넘긴 배치를 거둘 폴리지(재사용)
        vector<FoliageComponent*> _listReady;         ///< 이번 프레임에 다시 계산할 폴리지(재사용 — 프레임마다 할당하지 않는다)
        vector<FoliageComponent*> _listStaleImpostor; ///< 임포스터가 낡아 통째로 다시 지을 폴리지(재사용)
        uint64                    _terrainSignature;  ///< `TerrainComponent::computeSceneEditSignature`(지형은 씬에 몇 개뿐이라 프레임마다 접어도 싸다)
        uint64                    _foliageSignature;  ///< 씬의 폴리지 컴포넌트 id 를 접은 값. 수만 보면 한 프레임에 하나가 빠지고 하나가 든 것을 놓친다
        uint8                     _bFollowing : 1;    ///< 지형 편집을 따라가는 폴리지가 남았다(가라앉기를 세는 중이거나 아직 낡았다)
    };

    // 셀 배치를 등록 · 해제하고 머티리얼을 만들어 구조를 쓴다 — 구조를 읽는 갱신(`FlushEnd` 의 LOD · 텍스처 스트리밍 · 오디오)보다 앞 단계다.
    // 지형 자리는 `FlushPostPhysics` 가 펼친 값을 읽는다(한 프레임 늦어도 되는 그리기 일).
    SW_SCENE_SUBSYSTEM( FoliageTerrainFollowerSubsystem, ApplyPostPhysics, SceneFrameAccess::make( SceneFrameAccess::DataTypeSet{ SceneDataType::Structure }, SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{ SceneDataType::Transform } ) )

    FoliageTerrainFollowerSubsystem::FoliageTerrainFollowerSubsystem( GameObjectManager& manager )
        : _manager{ manager }
        , _listBuilding{}
        , _listReady{}
        , _listStaleImpostor{}
        , _terrainSignature{}
        , _foliageSignature{}
        , _bFollowing{ SW_FALSE }
    {
    }

    void FoliageTerrainFollowerSubsystem::onSceneCleared()
    {
        _listBuilding.clear();
        _listReady.clear();
        _listStaleImpostor.clear();
        _terrainSignature = 0;
        _foliageSignature = 0;
        _bFollowing       = SW_FALSE;
    }

    void FoliageTerrainFollowerSubsystem::update( GameSeconds /*deltaTime*/ )
    {
        // 지형 편집은 변경 알림으로 받는다 — 지형 세대를 접은 값이 바뀌었거나 폴리지가 들고 났을 때만 폴리지마다 아래 지형을 찾는다.
        // 프레임마다 폴리지마다 지형을 찾아 세대를 견주지 않는다(언리얼 폴리지도 랜드스케이프 편집 알림을 받아 다시 놓는다).
        const ComponentRegistry::View<FoliageComponent> listFoliage      = _manager.getComponentRegistry().getAll<FoliageComponent>();
        const uint64                                    signature        = TerrainComponent::computeSceneEditSignature( _manager );
        uint64                                          foliageSignature = listFoliage.size(); // 폴리지 컴포넌트는 볼륨마다 하나라 프레임마다 접어도 싸다(지형 서명과 같다)
        for ( const FoliageComponent* pFoliage : listFoliage )
        {
            foliageSignature = Hash::compute<HashAlgorithm::Local>( foliageSignature, pFoliage->getComponentID() );
        }
        const bool bChanged     = signature != _terrainSignature || foliageSignature != _foliageSignature;
        _terrainSignature       = signature;
        _foliageSignature       = foliageSignature;
        const bool bFollow      = _bFollowing == SW_TRUE || bChanged;
        bool       bStillFollow = false;
        // 순회 안에서는 레지스트리를 바꾸지 않는다(`forEachComponentOfType` 의 공유 잠금) - 차례가 온 것을 모은 뒤 밖에서 다시 계산한다.
        // 메시를 다시 읽어 임포스터 서술이 바뀐 폴리지는 통째로 다시 짓는다(지형 편집 몫도 함께 따라간다).
        _listBuilding.clear();
        _listReady.clear();
        _listStaleImpostor.clear();
        for ( FoliageComponent* pFoliage : listFoliage )
        {
            if ( pFoliage->isPendingDestroy() )
                continue;
            // 넘긴 배치를 받기 전에는 다시 짓지 않는다. 받은 뒤 다음 프레임에 그 사이의 편집을 본다.
            if ( pFoliage->isPlacementBuilding() )
            {
                _listBuilding.push_back( pFoliage );
                bStillFollow = true;
                continue;
            }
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
        if ( _listBuilding.empty() == false )
        {
            const FrameTimeBudget budget = _manager.makeStartPieceBudget(); // 씬의 폴리지가 나눠 쓴다
            for ( FoliageComponent* pFoliage : _listBuilding )
            {
                (void)pFoliage->continuePlacement( budget ); // 아직이면 다음 프레임에 다시 본다
            }
        }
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
