/**
 * @file InputCommandBuffer.h
 * @brief 커맨드 입력을 정의합니다.
 * @details 틱마다의 방향(넘패드 1..9)과 버튼을 쌓아 두고, "f,f+2", "qcf+1", "d/f+1+2", "F+4"(누른 채) 같은 기술 커맨드가 방금 완성됐는지 본다.
 *          격투 게임(철권, 스트리트 파이터)과 액션 게임의 콤보 입력이 쓴다.
 *          방향은 절대값(6 이 오른쪽)으로 쌓고, 맞춰 볼 때 바라보는 쪽으로 뒤집는다. 앞은 상대 쪽이다.
 *          같은 입력이면 같은 결과가 나오는 결정적 계산이라 롤백 넷코드에서 다시 돌려도 된다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/RingBuffer.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 한 틱의 입력입니다. 방향은 넘패드 표기이며 5 가 가운데, 6 이 오른쪽, 8 이 위입니다. */
    REFLECT()
    struct SW_GAME_API InputFrame
    {
        REFLECT_BODY();
        PROPERTY()
        uint16 _buttons{ 0 };
        PROPERTY( Min = 0, Max = 9 )
        uint8 _direction{ 5 }; ///< 넘패드 1..9. 0 은 입력이 방향을 적지 않은 경우라 받는다
    };
} // namespace sw

namespace sw
{
    /** @brief 커맨드의 한 단계입니다. */
    struct InputCommandStep
    {
        uint16 _buttons{ 0 };      ///< 이 단계에서 새로 눌러야 하는 버튼(모두). 1~2 틱 차이는 동시로 본다
        uint8  _direction{ 0 };    ///< 0 = 상관없음, 1..9 = 앞 기준 넘패드
        uint8  _bHold{ SW_FALSE }; ///< 방향을 새로 넣지 않아도 된다(누르고 있기)
    };
} // namespace sw

namespace sw
{
    /** @brief 기술 하나의 커맨드입니다. */
    struct InputCommand
    {
        hashed_string            _id{};
        vector<InputCommandStep> _listStep{};
        int32                    _maxGap{ 10 };  ///< 단계 사이 최대 틱
        int32                    _priority{ 0 }; ///< 여럿이 완성되면 높은 것이 이긴다. 같으면 단계가 많은 것, 그것도 같으면 방향과 버튼을 더 많이 적은 것이 이긴다("qcf+1" 과 "d/f+1" 이 "1" 을 이긴다)
    };
} // namespace sw

namespace sw
{
    /**
     * @class InputCommandParser
     * @brief 철권 표기를 읽습니다. 쉼표로 단계를 나누고, 단계는 `방향+버튼+버튼` 입니다.
     * @details 방향은 f, b, u, d, n 과 u/f, d/f, u/b, d/b 를 쓰며 대문자는 누른 채라는 뜻이다.
     *          줄임 표기는 qcf(d,d/f,f), qcb(d,d/b,b), dp(f,d,d/f) 이다.
     *          버튼 이름은 `setButtonNames` 로 정하며 기본값은 "1,2,3,4" 이다.
     */
    class SW_GAME_API InputCommandParser
    {
    public:
        InputCommandParser();

        /** @brief 버튼 이름을 쉼표 · 공백으로 나눠 정합니다. 비었거나 `InputFrame::_buttons` 의 비트 수(16)를 넘거나 같은 이름이 둘이면 false 이고 앞 이름을 그대로 둡니다. */
        [[nodiscard]] bool setButtonNames( string_view names );
        /** @brief 커맨드를 읽습니다. 모르는 낱말이 있으면 false 입니다. */
        [[nodiscard]] bool parse( string_view notation, InputCommand& outCommand ) const;

    private:
        [[nodiscard]] bool parseStep( string_view token, vector<InputCommandStep>& outListStep ) const;
        /** @brief 버튼 이름의 비트입니다. 모르는 이름이면 0 입니다. */
        [[nodiscard]] uint16 findButtonBit( string_view name ) const;

    private:
        vector<string> _listButtonName;
    };
} // namespace sw

namespace sw
{
    /**
     * @class InputCommandBuffer
     * @brief 지난 몇십 틱의 입력을 쌓아 둔 버퍼입니다. 매 고정 틱 `push` 한 뒤 `findCompleted` 로 이번 틱에 끝난 커맨드를 고릅니다.
     * @details Core 의 링(`RingBuffer`)이 리플렉션 프로퍼티라서 롤백 키트는 스키마 결합형(`LayoutSerializer`)으로 그대로 싣습니다.
     *          링은 쌓인 값만 오래된 것부터 싣고(시작 위치 · 지난 슬롯 값은 싣지 않는다), 용량보다 많이 담은 입력은 읽기에서 거절된다.
     *          같은 입력 내력이면 `clear` 와 덮어쓰기를 거쳐도 같은 바이트다.
     */
    REFLECT()
    class SW_GAME_API InputCommandBuffer
    {
    public:
        REFLECT_BODY();
        static constexpr int32  kSimultaneousFrames = 2;  ///< 버튼 둘을 이 틱 안에 누르면 동시
        static constexpr uint32 kFrameCapacity      = 64; ///< 쌓아 두는 틱 수(링 용량, 2 의 거듭제곱). 스키마 결합형의 `MaxCount` 도 이 값이다

        void push( const InputFrame& frame ) { _ring.push( frame ); }
        void clear() { _ring.clear(); }
        /** @brief 이번 틱에 완성됐으면 true 입니다. @p facing 이 -1 이면 왼쪽을 보며 앞이 4 입니다. */
        bool isCompleted( const InputCommand& command, int32 facing ) const;
        /** @brief 이번 틱에 완성된 커맨드 가운데 우선도가 가장 높은 것을 반환합니다. 없으면 nullptr 입니다. */
        const InputCommand* findCompleted( const vector<InputCommand>& listCommand, int32 facing ) const;
        /** @brief 함께 완성된 두 커맨드 가운데 @p candidate 가 @p best 를 이기면 true 입니다. 규칙은 `InputCommand::_priority` 설명과 같고, 기술 목록을 따로 고르는 키트도 이 함수로 고릅니다. */
        static bool isHigherPriority( const InputCommand& candidate, const InputCommand& best );

        /** @brief 지금 쌓인 프레임 수입니다. `push` 한 수이며 용량에서 멈춥니다. */
        int32 getFrameCount() const { return static_cast<int32>( _ring.size() ); }
        /** @brief @p framesAgo 틱 전의 입력입니다(0 이 이번 틱). 쌓인 수 밖이면 중립 입력입니다. */
        const InputFrame& getFrame( int32 framesAgo ) const;
        /** @brief 바라보는 쪽에 맞춰 뒤집은 방향입니다. */
        static uint8 mirrorDirection( uint8 direction, int32 facing );

    private:
        bool matchesStep( const InputCommandStep& step, int32 framesAgo, int32 facing ) const;

    private:
        PROPERTY( MaxCount = kFrameCapacity )
        RingBuffer<InputFrame, kFrameCapacity> _ring{}; ///< 오래된 틱부터 새 틱 순서
    };
} // namespace sw
