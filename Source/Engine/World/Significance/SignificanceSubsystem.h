/**
 * @file SignificanceSubsystem.h
 * @brief 프레임마다 한 번 `SignificanceComponent` 의 단계를 정하는 씬 서브시스템입니다.
 * @details 가장 가까운 `SignificanceSourceComponent` 까지의 거리로 단계를 고르고, 태그별 단계 수 제한을 가까운 것부터 채운다.
 *          원천이 하나도 없으면 모두 0 단계(매 프레임)다. 상태는 컴포넌트가 든다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"

namespace sw
{
    class GameObjectManager;
    class SignificanceComponent;

    /** @class SignificanceSubsystem @brief 중요도 단계 배정입니다. */
    class SW_API SignificanceSubsystem final : public ISceneSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::derived();
        /** @brief 씬 서브시스템 등록 줄입니다(`SW_SCENE_SUBSYSTEM` 가 정의한다). */
        static const SceneSubsystemRegistration& getSceneSubsystemRegistration();
        SW_SUBSYSTEM_NAME( "SignificanceSubsystem" );

        explicit SignificanceSubsystem( GameObjectManager& manager );

        void update( GameSeconds deltaTime ) override;
        void onSceneCleared() override;

    private:
        /** @brief 이번 프레임의 대상 하나입니다. */
        struct Entry
        {
            SignificanceComponent* _pComponent{ nullptr };
            float32                _distance{ 0.0f };
            uint32                 _tagHash{ 0 };
            uint32                 _tier{ 0 };
        };

        GameObjectManager& _manager;
        vector<float3>     _listSource; ///< 프레임 안에서만 쓰는 작업 목록
        vector<Entry>      _listEntry;
        vector<uint32>     _listTierCount;
    };
} // namespace sw
