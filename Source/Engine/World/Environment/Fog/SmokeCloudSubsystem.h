/**
 * @file SmokeCloudSubsystem.h
 * @brief 씬의 연막 시간을 흘리는 씬 서브시스템입니다.
 * @details 낸 구멍(`SmokeHoleQueueSubsystem`)을 게임 스레드에서 가져와 구름에 싣는다.
 */
#pragma once
#include "Core/Container/vector.h"

#include "Engine/World/Environment/Fog/SmokeCloudComponent.h"
#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"

namespace sw
{
    class GameObjectManager;

    /** @class SmokeCloudSubsystem @brief 연막 구름의 시간을 흘리고 낸 구멍을 싣습니다. */
    class SW_API SmokeCloudSubsystem final : public ISceneSubsystem
    {
    public:
        /** @brief 상태(나이 · 구멍)는 구름 컴포넌트가 든다. */
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::derived();
        /** @brief 씬 서브시스템 등록 줄입니다(`SW_SCENE_SUBSYSTEM` 가 정의한다). */
        static const SceneSubsystemRegistration& getSceneSubsystemRegistration();
        SW_SUBSYSTEM_NAME( "SmokeCloudSubsystem", MemoryTag::Scene );

        explicit SmokeCloudSubsystem( GameObjectManager& manager );

        void update( GameSeconds deltaTime ) override;
        void onSceneCleared() override {}

    private:
        GameObjectManager& _manager;
        vector<SmokeHole>  _takenList; ///< 매 프레임 다시 쓰는 그릇
    };
} // namespace sw
