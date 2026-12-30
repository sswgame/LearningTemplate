#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"

#include "Foundation/Reflection/ReflectedFieldRead.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct GameModeDevEntries
     * @brief `GameModeComponent` 의 개발 명령 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct GameModeDevEntries final : DevEntryExtension<GameModeDevEntries, GameModeComponent>
    {
        REFLECT_BODY();

        /** @brief 컴퓨터 쪽을 세워 두거나(@p held 1) 다시 돌립니다(0). 시나리오가 봇의 난수 · 피해 없이 사람 쪽 규칙만 볼 때 쓴다. 판을 다시 열어도 그대로다(키트마다 명령 · 깃발을 따로 두지 않는다). */
        FUNCTION( DevCommand = "gamemode.holdbots", Tooltip = "1 keeps the computer players and enemies of this game mode still and harmless, 0 lets them act again" )
        void setBotsHeld( int32 held ) { ReflectedFieldRead::write<bool>( getTarget(), "_bBotsHeld", held != 0 ); }
    };
} // namespace sw

#include "GameModeDevEntries.cpp.gen.inl"
