/**
 * @file GuardDemoComponent.h
 * @brief AI 감각(`AIPerception`)과 록온(`LockOnSelector`)의 시연입니다 — 경비 하나가 자극 원천을 보고 듣고 기억하며, 보이는 것 가운데 하나를 쥡니다.
 * @details 자극은 씬의 공간 색인(`AIStimulusSourceComponent`)에서 직접 받고, 시야는 격자(`NavGrid`)의 벽이 가린다. 록온 후보는 지금 기억하는 대상이다 — 보이지 않게 되면 유예 뒤에,
 *          잊거나 멀어지면 바로 풀린다. 시나리오: `dev/game/automation/gameplay/perception.scenario.xml` · `lock_on.scenario.xml`(무대 maps/gameplay/guard_demo).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Character/AI/AIPerception.h"
#include "Game/Framework/Runtime/Character/Combat/LockOnSelector.h"
#include "Game/Framework/Runtime/Character/Navigation/NavGrid.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class GuardDemoComponent
     * @brief 프레임마다 감각을 돌려 보인 · 들린 대상의 이름을 상태 칸에 적고, 록온을 유지합니다. 록온은 개발 명령 `guard.lock` · `guard.cycle` · `guard.release` 가 겁니다.
     */
    REFLECT( Category = "FeatureDemo", DisplayName = "Guard Demo", Tooltip = "Senses stimulus sources (sight, hearing, memory) and locks on to one of them" )
    class GuardDemoComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit GuardDemoComponent( GameObject& owner );
        ~GuardDemoComponent() override;

        /** @brief 보이는 대상 가운데 가장 좋은 것을 쥡니다. 없으면 풀리고 false 입니다. */
        bool lockOnBestTarget();
        /** @brief 지금 대상에서 오른쪽(@p direction 1)이나 왼쪽(-1)의 다음 대상으로 넘깁니다. */
        void cycleLockOnTarget( int32 direction );
        /** @brief 록온을 놓습니다. */
        void clearLockOn();

        const hashed_string& getLockedTarget() const { return _lockedTarget; }

    protected:
        void               serializeGameState( StateIO& io ) override;
        [[nodiscard]] bool startGame() override;
        void               updateGame( GameSeconds frameTime ) override;

    private:
        /** @brief 이 오브젝트의 눈 자리와 앞 방향(로컬 +Z)입니다. 씬 컴포넌트가 없으면 false 입니다. */
        [[nodiscard]] bool tryGetEye( float3& outEye, float3& outForward ) const;
        /** @brief 기억하는 대상을 록온 후보로 옮깁니다(지금 보이는 것만 `_bVisible`). */
        void collectLockOnCandidates( vector<LockOnCandidate>& outListCandidate ) const;
        /** @brief 눈 자리와 록온 후보를 함께 읽습니다. 눈을 읽지 못하면 false 입니다(후보는 모으지 않는다). */
        [[nodiscard]] bool tryGetEyeAndCandidates( float3& outEye, float3& outForward, vector<LockOnCandidate>& outListCandidate ) const;
        /** @brief 오브젝트 id 의 이름입니다. 0 이거나 사라졌으면 빈 이름입니다. */
        [[nodiscard]] hashed_string findName( uint64 objectID ) const;
        /** @brief 록온 대상 이름을 상태 칸에 적습니다. */
        void refreshLockedTarget() { _lockedTarget = findName( _lockOn.getTarget() ); }

    private:
        PROPERTY( Category = "Perception", DisplayName = "Team", Min = 0, Max = 3, Tooltip = "Stimulus sources of this team are ignored" )
        int32 _team{ 1 };
        PROPERTY( Category = "Perception", DisplayName = "Grid Size", Min = 1, Tooltip = "Cells along each side of the sight grid" )
        int32 _gridSize{ 32 };
        PROPERTY( Category = "Perception", DisplayName = "Senses" )
        AIPerceptionSettings _perceptionSettings;
        PROPERTY( Category = "Perception", DisplayName = "Wall Name", Tooltip = "Objects with this base name block sight on their grid cell" )
        hashed_string _wallName{};
        PROPERTY( Category = "Perception", DisplayName = "Grid Origin", Units = m, Meta = "Shape=Point, ShapeOrigin=Scene" )
        float3 _gridOrigin{ -16.0f, 0.0f, -16.0f };
        PROPERTY( Category = "Perception", DisplayName = "Grid Cell Size", Min = 0.01, Units = m )
        float32 _gridCellSize{ 1.0f };
        PROPERTY( Category = "Lock On", DisplayName = "Max Distance", Min = 0.01, Units = m )
        float32 _lockMaxDistance{ 9.0f };
        PROPERTY( Category = "Lock On", DisplayName = "Break Distance", Min = 0.01, Units = m )
        float32 _lockBreakDistance{ 10.0f };
        PROPERTY( Category = "Lock On", DisplayName = "Lost Sight Grace", Min = 0.0, Units = s )
        Duration _lockLostSightGrace{ Duration::fromMilliseconds( 500 ) };

        PROPERTY( RuntimeState )
        hashed_string _seenTarget{}; ///< 지금 보이는 대상 가운데 가장 가까운 것(없으면 빈 이름)
        PROPERTY( RuntimeState )
        hashed_string _heardTarget{}; ///< 이번에 들린 대상(없으면 빈 이름)
        PROPERTY( RuntimeState )
        hashed_string _lockedTarget{}; ///< 쥔 대상(없으면 빈 이름)
        PROPERTY( RuntimeState, Min = 0 )
        int32 _rememberedCount{ 0 }; ///< 기억하는 대상 수(보이지 않아도 기억 시간 안이면 센다)

        PROPERTY( NoSave )
        AIPerception _perception;
        PROPERTY( NoSave )
        LockOnSelector _lockOn;
        PROPERTY( NoSave )
        NavGrid _sightGrid;
    };
} // namespace sw
