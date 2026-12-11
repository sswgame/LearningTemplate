/**
 * @file TurnOrder.h
 * @brief 턴 순서를 정합니다. 라운드제와 타임라인제를 지원합니다.
 * @details 라운드제는 매 라운드 우선도가 높은 순, 같으면 속도가 빠른 순으로 정하고, 속도도 같으면 시드 난수로 정합니다.
 *          드래곤 퀘스트와 포켓몬(기술 우선도)이 이 방식입니다.
 *          타임라인제는 속도가 빠를수록 차례가 자주 돌아오고, 지연과 미리 보기를 지원합니다. FFX 와 씨 오브 스타즈의 차례 표시가 이 방식입니다.
 *          행동 자체(피해, 효과)는 어빌리티 시스템이 처리합니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"

#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Base/Random/GameRandom.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class ValidationContext;

    /** @brief 턴 순서 방식입니다. 리플렉션 열거(상태 칸이 값으로 싣는다)입니다. */
    ENUM()
    enum class TurnOrderMode : uint8
    {
        Rounds = 0, ///< 한 라운드에 모두 한 번씩 행동한다
        Timeline    ///< 빠른 쪽이 여러 번 행동한다. 행동할 때마다 다음 차례까지의 시간이 다시 찬다
    };

    /** @brief `TurnOrder` 의 행위자 하나입니다. 리플렉션 구조체 — `TurnOrder` 의 상태 칸(`vector`)이 원소로 싣는다. */
    REFLECT()
    struct TurnOrderCombatant
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.01 ) // `TurnOrder::kMinSpeed` — 타임라인제가 속도로 나눈다
        float32 _speed{ 1.0f };
        PROPERTY( Min = 0 )
        float32 _gauge{ 0.0f }; ///< 타임라인제에서 다음 차례까지 남은 양
        PROPERTY()
        int32 _combatantID{}; ///< 더할 때 채운다(`add`)
        PROPERTY()
        int32 _priority{ 0 };
        PROPERTY()
        uint32 _tieBreak{ 0 };
    };

    /**
     * @class TurnOrder
     * @brief 게임이 정한 번호(`combatantID`)로 행위자를 넣고 차례를 꺼냅니다.
     * @details 행위자가 쓰러지면 `removeCombatant`, 속도가 바뀌면 `setSpeed` 를 부릅니다. 타임라인제에서는 남은 양을 새 속도의 비율로 옮깁니다.
     */
    REFLECT( ReadValidate = validateRead )
    class SW_GAME_API TurnOrder
    {
    public:
        REFLECT_BODY();

        static constexpr float32 kTimelineThreshold = 100.0f; ///< 타임라인제에서 게이지가 이만큼 차면 차례가 온다
        static constexpr float32 kMinSpeed          = 0.01f;  ///< 속도의 하한이다(타임라인제가 속도로 나눈다)

        void initialize( TurnOrderMode mode, uint32 seed );
        void addCombatant( int32 combatantID, float32 speed );
        void removeCombatant( int32 combatantID );
        void setSpeed( int32 combatantID, float32 speed );
        /** @brief 라운드제에서 이번 라운드에 고른 행동의 우선도를 정합니다. 높을수록 먼저 행동하며, 다음 라운드 순서를 정할 때 씁니다. */
        void setPriority( int32 combatantID, int32 priority );
        /**
         * @brief 타임라인제에서 차례를 @p amount 만큼 늦춥니다. 지연 공격이나 기절에 씁니다.
         * @param amount 0..1 범위의 비율입니다. 1 은 한 차례 전체이고, 음수면 차례를 앞당깁니다.
         */
        void delayCombatant( int32 combatantID, float32 amount );
        /** @brief 라운드제에서 지금 라운드의 순서를 버리고 다음 `next` 에서 다시 정합니다. 모두 행동을 고른 뒤 부릅니다. */
        void restartRound();

        /** @brief 다음 차례의 행위자입니다. 아무도 없으면 없음입니다. */
        optional<int32> next();
        /** @brief 앞으로 올 차례 @p count 개를 미리 봅니다. 상태는 바꾸지 않습니다. */
        void  previewOrder( int32 count, vector<int32>& outListCombatant ) const;
        int32 getRound() const { return _round; }
        int32 getCombatantCount() const { return static_cast<int32>( _listCombatant.size() ); }
        /** @brief 이 번호의 행위자가 들어 있으면 true 입니다. 주인이 자기 명단과 맞는지 볼 때 씁니다. */
        [[nodiscard]] bool hasCombatant( int32 combatantID ) const;

        /**
         * @brief 행위자 목록, 라운드 대기열, 난수, 라운드 번호, 모드(리플렉션 상태 칸)를 씁니다. 행위자마다 속도, 게이지, id, 우선도, 동률 깨기 값을 씁니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 데이터가 깨졌거나 번호가 겹치거나 대기열에 없는 행위자가 있으면 false 를 돌려주고 상태는 그대로 둡니다.
         */
        SW_DECLARE_STATE_IO();
        /** @brief 읽기 검사입니다(겹친 번호 · 대기열의 없는 행위자). 턴 순서를 칸으로 든 형식의 상태 읽기도 이 검사를 탄다. */
        void validateRead( ValidationContext& context ) const;

    private:
        using Combatant = TurnOrderCombatant;

        Combatant*   findCombatant( int32 combatantID );
        void         makeRoundQueue( vector<int32>& outListQueue, const vector<Combatant>& listCombatant, GameRandom& random ) const;
        static int32 popTimeline( vector<Combatant>& listCombatant );

    private:
        PROPERTY( RuntimeState )
        vector<Combatant> _listCombatant{};
        PROPERTY( RuntimeState )
        vector<int32> _listRoundQueue{}; ///< 라운드제에서 이번 라운드에 남은 차례(앞부터)
        PROPERTY( RuntimeState )
        GameRandom _random;
        PROPERTY( RuntimeState, Min = 0 )
        int32 _round{ 0 };
        PROPERTY( RuntimeState )
        TurnOrderMode _mode{ TurnOrderMode::Rounds };
    };
} // namespace sw
