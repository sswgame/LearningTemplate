/**
 * @file FarmVillagerComponent.h
 * @brief 마을 사람 한 명의 걷는 몸 — 마을 디렉터가 적은 일정상 위치를 `NavAgent` 로 쫓아 자기 메시를 옮깁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Base/GameMode/GameComponent.h"
#include "Game/Framework/Runtime/Character/Navigation/NavAgent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    class GameObjectHandle;

    /**
     * @class FarmVillagerComponent
     * @brief `TickGroup::PostUpdate` 에서 디렉터를 읽기만 하고 자기 오브젝트의 메시에만 씁니다. 디렉터는 핸들로 들고 매 프레임 풉니다.
     * @details 몸은 디렉터의 내비 격자 위를 걷는 `NavAgent` 다(가속 한계 · 도착 감속 · 다른 마을 사람의 일정상 위치에서 떨어지기 · 막힌 칸 미끄러지기).
     *          목표는 매 틱 일정상 위치이고, 일정상 위치가 디렉터의 `getBodySnapDistance` 넘게 떨어지면(처음 · 시계 감기) 그 자리에 놓는다.
     *          걷는 상태는 뷰의 것이라 저장하지 않는다 — 복원하면 일정상 위치에 놓인다.
     */
    REFLECT( Category = "Farming", DisplayName = "Farm Villager View", Tooltip = "Walks one villager's body after its scheduled position on the village nav grid" )
    class SW_KIT_API FarmVillagerComponent : public GameComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate; ///< 마을 디렉터(PrePhysics)가 이 프레임의 일정을 흘린 뒤에 읽는다.

        explicit FarmVillagerComponent( GameObject& owner );
        ~FarmVillagerComponent() override = default;

        void onTick( TickContext& context ) override;

        /** @brief 따라갈 디렉터와 마을 사람 번호를 정합니다(디렉터가 스폰한 뒤 부른다). */
        void assignVillager( GameObjectHandle gameMode, int32 npcIndex );

    private:
        /** @brief 중요도가 간이 단계를 오가면 디렉터의 일정 계산 곱기를 맞춥니다(틱 뒤). */
        void applyScheduleLOD( GameObjectManager& manager );

    private:
        PROPERTY( Category = "Villager", DisplayName = "NPC Index", Tooltip = "Index of the schedule NPC this body follows" )
        int32 _npcIndex{ constant::invalid_index::kInt32 };
        PROPERTY( Category = "Villager", DisplayName = "Height Offset", Tooltip = "Lift above the ground point", Units = m )
        float32 _heightOffset{ 0.5f };

        PROPERTY( Transient )
        NavAgent _agent;
        PROPERTY( Transient )
        vector<float3> _listGoal; ///< 목표 한 점(`NavAgent::followPath` 가 받는 모양)
        PROPERTY( Transient )
        vector<float3> _listNeighbor; ///< 이번 틱 떨어질 이웃(다른 마을 사람의 일정상 위치)
        PROPERTY( Transient )
        uint8 _bPlaced : 1; ///< 몸을 한 번이라도 일정상 위치에 놓았다
        PROPERTY( Transient )
        uint8 _bSimplified : 1; ///< 일정 계산을 간이 단계로 두었다
    };
} // namespace sw
