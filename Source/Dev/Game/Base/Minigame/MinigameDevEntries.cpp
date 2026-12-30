#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Base/Minigame/IMinigameMatchmaking.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kMinigameField{};
        template <>
        constexpr PrivateField<&MinigameSubsystem::_lastResult> kMinigameField<struct LastResult>{};
    } // namespace

    /**
     * @struct MinigameDevEntries
     * @brief `MinigameSubsystem` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct MinigameDevEntries final : DevEntryExtension<MinigameDevEntries, MinigameSubsystem>
    {
        REFLECT_BODY();

        /** @brief 쌓인 칸 수입니다(켜진 미니게임 + 덮인 미니게임). */
        FUNCTION( Watch = "Minigame.Depth", Tooltip = "Stacked minigames (the active one and the ones it covers)" )
        uint32 getDepth() const { return getTarget().getStack().getDepth(); }
        /** @brief 켜진 미니게임 이름입니다. 없거나 맵을 기다리는 중이면 `none` 입니다. */
        FUNCTION( Watch = "Minigame.Active", Tooltip = "Name of the active (top) minigame; none without one (also while it waits for its map)" )
        string describeActive() const
        {
            const MinigameDef* const pActive = getTarget().isEntering() ? nullptr : getTarget().findActiveDefinition();
            return pActive != nullptr ? string( pActive->_name.c_str() ) : string( "none" );
        }
        /** @brief 마지막으로 넘긴 결과 이름입니다. 넘긴 결과가 없으면 `none`, 결과 없이 나왔으면 빈 글입니다. */
        FUNCTION( Watch = "Minigame.LastResult", Tooltip = "Result handed over by the last finished minigame (after its scene was restored); none before one finished" )
        string describeLastResult() const { return kMinigameField<LastResult>.read( getTarget() )._minigame.empty() ? string( "none" ) : string( kMinigameField<LastResult>.read( getTarget() )._resultName.c_str() ); }
    };
} // namespace sw

#include "MinigameDevEntries.cpp.gen.inl"
