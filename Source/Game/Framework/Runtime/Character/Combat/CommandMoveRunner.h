/**
 * @file CommandMoveRunner.h
 * @brief 커맨드로 기술을 내고 후딜을 다른 기술로 캔슬합니다(던전앤파이터 · 건즈의 커맨드 · 캔슬).
 * @details 커맨드 해석은 `InputCommandBuffer`, 프레임 · 캔슬 창은 `MoveTimeline` 을 그대로 씁니다. 격투 게임과 같은 부품이라 액션 RPG · 슈터가 함께 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Character/Combat/MoveFrameData.h"
#include "Game/Framework/Runtime/Character/Input/InputCommandBuffer.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 기술이 나갈 때 하는 일입니다. */
    ENUM()
    enum class CommandMoveEffect : uint8
    {
        Attack = 0, ///< 공격한다
        Awaken,     ///< 각성 상태를 연다
        SwapWeapon  ///< 다음 무기로 바꾼다(후딜 중이면 무기 교체 캔슬 — 던전앤파이터 · 건즈)
    };

    /** @brief 커맨드 기술 하나입니다. 프레임 수는 60 Hz 걸음 기준입니다. */
    REFLECT()
    struct SW_GAME_API CommandMoveDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required, Tooltip = "Command notation such as 1, f,f+1 or 1+2 (InputCommandParser)" )
        string _command{};
        PROPERTY( Min = 1 )
        int32 _startup{ 1 };
        PROPERTY( Min = 1 )
        int32 _active{ 1 };
        PROPERTY( Min = 0 )
        int32 _recovery{ 0 };
        PROPERTY( Min = 0.0, Tooltip = "Damage multiplier over the basic attack" )
        float32 _damageScale{ 1.0f };
        PROPERTY( Tooltip = "Moves that may interrupt the recovery of this move" )
        vector<hashed_string> _listCancelInto{};
        PROPERTY( Tooltip = "What the move does when it becomes active" )
        CommandMoveEffect _effect{ CommandMoveEffect::Attack };
    };
} // namespace sw

namespace sw
{
    /**
     * @class CommandMoveRunner
     * @brief 걸음마다 입력을 받아 완성된 커맨드의 기술을 진행합니다. 진행 중이면 후딜 캔슬 창에 든 기술만 끼어듭니다.
     */
    class SW_GAME_API CommandMoveRunner
    {
    public:
        CommandMoveRunner();

        /** @brief 기술 목록을 겁니다. 커맨드를 읽지 못하는 기술이 하나라도 있으면 오류를 남기고 false 이며 비웁니다. */
        [[nodiscard]] bool setMoves( const vector<CommandMoveDef>& listMove );
        /** @brief 쌓인 입력과 진행 중인 기술을 버립니다(기술 목록은 남는다). */
        void reset();
        /**
         * @brief 한 걸음(1/60 초) 진행합니다.
         * @return 이번 걸음에 지속 프레임이 시작한 기술의 순번입니다(공격 판정을 낼 때). 없으면 비어 있습니다.
         */
        optional<int32> step( const InputFrame& frame, int32 facing );

        bool                  hasMoves() const { return _listMove.empty() == false; }
        const CommandMoveDef& getMove( int32 index ) const { return _listMove[static_cast<size_t>( index )]; }
        /** @brief 지금 진행 중인 기술입니다. 없으면 nullptr 입니다. */
        const CommandMoveDef* getPlayingMove() const;
        /** @brief 후딜을 캔슬해 끼어든 횟수입니다. */
        int32 getCancelCount() const { return _cancelCount; }

    private:
        vector<CommandMoveDef> _listMove;
        vector<InputCommand>   _listCommand; ///< `_listMove` 와 같은 순서
        InputCommandBuffer     _buffer;
        MoveTimeline           _timeline;
        int32                  _playing; ///< `_listMove` 의 순번. 진행 중이 아니면 -1
        int32                  _cancelCount;
        uint16                 _heldButtons; ///< 지난 걸음의 누름. 한 걸음 어긋난 동시 누름(1+2)을 함께 눌린 것으로 본다
    };
} // namespace sw
