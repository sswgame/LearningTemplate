/**
 * @file SmokeHoleQueueSubsystem.h
 * @brief 이번 프레임에 낸 연막 구멍을 모으는 씬 서브시스템입니다.
 * @details 사격 · 폭발 · 휘두름 · 차량이 어느 스레드에서든 `addHole` 로 내고, 연막 구름의 시간을 흘리는 `SmokeCloudSubsystem` 이 게임 스레드에서 가져간다 — 병렬 틱의 시야 질의는 바뀌지 않는 목록을 읽는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"

#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/World/Physics/Smoke/SmokeHole.h"

namespace sw
{
    class GameObjectManager;

    /** @class SmokeHoleQueueSubsystem @brief 낸 구멍을 가져갈 때까지 듭니다. */
    class SW_API SmokeHoleQueueSubsystem final : public ISceneSubsystem
    {
    public:
        /** @brief 접수 목록은 프레임 안에서 비운다. */
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::derived();
        /** @brief 씬 서브시스템 등록 줄입니다(`SW_SCENE_SUBSYSTEM` 가 정의한다). */
        static const SceneSubsystemRegistration& getSceneSubsystemRegistration();
        SW_SUBSYSTEM_NAME( "SmokeHoleQueueSubsystem", MemoryTag::Physics );

        explicit SmokeHoleQueueSubsystem( GameObjectManager& manager );

        /** @brief 구멍 하나를 냅니다. 틱 본문에서도 부른다 — const 매니저로 받는다(`getMutableManager` 는 틱 중 단언). 연막이 없으면 아무 일도 하지 않습니다. */
        static void addHole( const GameObjectManager& manager, const SmokeHole& hole );
        /** @brief 쌓인 구멍을 @p outListHole 로 옮깁니다. */
        void take( vector<SmokeHole>& outListHole );
        void onSceneCleared() override;

    private:
        /** @brief 접수 목록은 잠금이 지키는 큐라 const 씬에서도 넣는다. */
        void push( const SmokeHole& hole ) const;

    private:
        mutable mutex                          _mutex;
        mutable vector<SmokeHole> _listPending SW_GUARDED_BY( _mutex );
    };
} // namespace sw
