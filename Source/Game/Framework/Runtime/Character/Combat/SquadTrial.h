/**
 * @file SquadTrial.h
 * @brief 분대전(`SquadBattle`) 한 판을 고정 걸음으로 돌립니다. 걸음마다의 버튼 기록(`SquadInputRun`)을 다시 넣으면 같은 피해가 나와 서버가 판을 다시 돌려 점수를 정합니다.
 * @details 결과는 정의 · 배율 · 씨앗 · 걸음마다의 버튼에만 달려 있다. 프레임 시간을 그대로 넣으면 기계마다 걸음이 갈라진다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Runtime/Character/Combat/SquadBattle.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Duration;

    /** @brief 판 안에서 누르는 버튼입니다. 값이 기록의 비트 번호라 뒤에만 더합니다. */
    ENUM()
    enum class SquadButton : uint8
    {
        Fire = 0, ///< 누르고 있는 버튼. 나머지는 누른 걸음에만 켠다
        Switch,
        AimMode,
        AimNext,
        Burst,
        Reload,
        Count,
    };

    /** @brief 같은 버튼으로 이어진 걸음 묶음 하나입니다. */
    struct SW_GAME_API SquadInputRun
    {
        static constexpr int32 kMaxStepCount = 15; ///< 한 묶음의 상한(0.25 초) — 누른 채로도 이 간격마다 서버에 닿는다

        uint32 _buttonMask{ 0 };
        int32  _stepCount{ 0 };

        static constexpr uint32 makeMask( SquadButton button ) { return 1u << static_cast<uint32>( button ); }

        /** @brief 메시지의 정수 하나로 묶습니다. */
        int32 pack() const;
        /** @brief 받은 정수를 풉니다. 모르는 버튼이나 1 ~ `kMaxStepCount` 밖의 걸음 수면 비어 있습니다. */
        [[nodiscard]] static optional<SquadInputRun> unpack( int32 packed );
    };

    /** @brief 걸음마다의 버튼을 묶음으로 모읍니다. */
    class SW_GAME_API SquadInputRecorder
    {
    public:
        void push( uint32 buttonMask );
        /** @brief 모으던 묶음까지 끝난 것으로 넘깁니다(판이 끝났을 때). */
        void flush();
        void clear();
        /** @brief 끝난 묶음을 가져갑니다. */
        vector<SquadInputRun> takeRuns();

    private:
        vector<SquadInputRun> _listRun{};
        SquadInputRun         _current{};
    };

    /** @brief 시간 제한이 있는 분대전 한 판입니다. */
    class SW_GAME_API SquadTrial
    {
    public:
        static constexpr float32 kStepSeconds = constant::time::kDefaultFixedStepSeconds;

        /** @brief 새 판을 엽니다. @p timeLimit 이 0 이면 시간 제한이 없습니다. 정의가 맞지 않으면(`SquadBattle::start`) false 이고 판이 돌지 않습니다. */
        [[nodiscard]] bool start( const SquadBattleDef& setup, const WeaponCatalog& weapons, const ProjectileCatalog& projectiles, const SquadBattle::Modifiers& modifiers, uint32 seed, Duration timeLimit );
        /** @brief 버튼 @p buttonMask 로 한 걸음 나아갑니다. 승패가 났거나 시간이 다 되면 판이 멎습니다. 멎은 판에는 아무 일도 하지 않습니다. */
        void step( const SquadBattleDef& setup, const ElementChart* pChart, uint32 buttonMask );
        void stop() { _bRunning = SW_FALSE; }

        bool               isRunning() const { return _bRunning == SW_TRUE; }
        const SquadBattle& getBattle() const { return _battle; }

    private:
        SquadBattle _battle{};
        int32       _stepCount{ 0 };
        int32       _stepLimit{ 0 }; ///< 0 이면 제한 없음
        uint8       _bRunning{ SW_FALSE };
    };
} // namespace sw
