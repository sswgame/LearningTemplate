/**
 * @file FoliageTerrainFollowerSubsystem.cpp
 * @brief 씬 하나의 폴리지가 아래 지형의 편집을 따라가게 합니다(씬 서브시스템). 컴포넌트 틱이 아니라 씬 프레임 단계라서 편집 모드(플레이 전)에서도 돈다.
 * @details 예전에는 `FoliageComponent::onTick` 이 지형 세대를 살폈다 - 편집 모드는 컴포넌트 틱이 돌지 않아 지형을 칠해도 폴리지가 낡은 채 남았고,
 *          시나리오 골든이 그 낡은 그림을 정답으로 담았다. 언리얼의 폴리지가 랜드스케이프 편집을 에디터에서 바로 따라가는 것과 같은 자리다.
 */
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Environment/Foliage/FoliageComponent.h"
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
        GameObjectManager& _manager;
    };

    SW_SCENE_SUBSYSTEM( FoliageTerrainFollowerSubsystem, FlushEnd, SceneFrameAccess::make( SceneDataKindSet{}, SceneDataKindSet{}, SceneDataKindSet{ SceneDataKind::Structure, SceneDataKind::Transform } ) )

    FoliageTerrainFollowerSubsystem::FoliageTerrainFollowerSubsystem( GameObjectManager& manager )
        : _manager{ manager }
    {
    }

    void FoliageTerrainFollowerSubsystem::update( float32 /*deltaTime*/ )
    {
        // 순회 안에서는 레지스트리를 바꾸지 않는다(`forEachComponentOfType` 의 공유 잠금) - 차례가 온 것을 모은 뒤 밖에서 다시 계산한다.
        // 메시를 다시 읽어 임포스터 서술이 바뀐 폴리지는 통째로 다시 짓는다(지형 편집 몫도 함께 따라간다).
        vector<FoliageComponent*> listReady;
        vector<FoliageComponent*> listStaleImpostor;
        for ( FoliageComponent* pFoliage : _manager.getComponentRegistry().getAll<FoliageComponent>() )
        {
            if ( pFoliage->isPendingDestroy() )
                continue;
            if ( pFoliage->hasStaleImpostor() )
                listStaleImpostor.push_back( pFoliage );
            else if ( pFoliage->followTerrainEdits( _manager ) )
                listReady.push_back( pFoliage );
        }
        for ( FoliageComponent* pFoliage : listStaleImpostor )
        {
            pFoliage->rebuildFoliage();
        }
        for ( FoliageComponent* pFoliage : listReady )
        {
            pFoliage->refreshFromTerrainEdits();
        }
    }
} // namespace sw
