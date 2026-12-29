/**
 * @file CommandMoveRunner.h
 * @brief 커맨드로 기술을 내고 후딜을 다른 기술로 캔슬합니다(던전앤파이터 · 건즈의 커맨드 · 캔슬).
 * @details 커맨드와 프레임 데이터는 `MoveCatalog` 의 기술 한 줄(`CommandMoveDef`)이고, 커맨드 해석은 `InputCommandBuffer`, 진행 · 캔슬 창은 `MoveTimeline` 을 그대로 씁니다. 격투 게임과 같은 부품이라 액션 RPG · 슈터가 함께 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Runtime/Character/Combat/MoveFrameData.h"
#include "Game/Framework/Runtime/Character/Input/InputCommandBuffer.h"

namespace sw
{
    /**
     * @class CommandMoveRunner
     * @brief 걸음마다 입력을 받아 완성된 커맨드의 기술을 진행합니다. 진행 중이면 후딜 캔슬 창에 든 기술만 끼어듭니다.
     */
    REFLECT( DevReflect )
    class SW_GAME_API CommandMoveRunner
    {
    public:
        REFLECT_BODY( DevReflect );
        CommandMoveRunner();

        /** @brief @p moves 에서 커맨드를 적은 기술을 표의 차례로 베껴 겁니다. 읽지 못하는 커맨드가 있거나 커맨드 기술이 하나도 없으면 오류를 남기고 false 이며 비웁니다. */
        [[nodiscard]] bool setMoves( const MoveCatalog& moves );
        /**
         * @brief 한 걸음(1/60 초) 진행합니다.
         * @return 이번 걸음에 지속 프레임이 시작한 기술의 순번입니다(공격 판정을 낼 때). 없으면 비어 있습니다.
         */
        optional<int32> step( const InputFrame& frame, int32 facing );

        bool                  hasMoves() const { return _listMove.empty() == false; }
        int32                 getMoveCount() const { return static_cast<int32>( _listMove.size() ); }
        const CommandMoveDef& getMove( int32 index ) const { return _listMove[static_cast<size_t>( index )]; }
        /** @brief 후딜을 캔슬해 끼어든 횟수입니다. */
        int32 getCancelCount() const { return _cancelCount; }

    private:
        /** @brief 쌓인 입력과 진행 중인 기술을 버립니다(기술 목록은 남는다). */
        FUNCTION( TestCallable )
        void reset();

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
