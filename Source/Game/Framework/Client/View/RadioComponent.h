/**
 * @file RadioComponent.h
 * @brief 방송을 돌려 듣는 라디오입니다(GTA 의 라디오 다이얼). 같은 오브젝트의 `AudioEmitterComponent` 가 소리를 냅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class RadioComponent
     * @brief `_dialButton` 을 누를 때마다 끔 → 첫 방송 → … → 끔으로 돕니다. 방송은 사운드 이벤트(반복)입니다.
     */
    REFLECT( Category = "Audio", DisplayName = "Radio", Tooltip = "Cycles through radio stations; needs an Audio Emitter on the same object" )
    class SW_GAME_API RadioComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( RadioComponent );

        explicit RadioComponent( GameObject& owner );
        ~RadioComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 다음 칸으로 돌리고 그 방송을 냅니다. */
        FUNCTION( Category = "Audio", DevCommand )
        void turnDial();

        FUNCTION( Watch = "Radio.Station", Tooltip = "0 off, otherwise the station number" )
        int32 getStation() const { return _station; }

    private:
        friend struct RadioComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 다이얼의 다음 칸입니다. 0(끔) → 1 … @p stationCount → 0 으로 돕니다. */
        static int32 computeNextStation( int32 station, int32 stationCount ) { return ( station + 1 ) % ( stationCount + 1 ); }

    private:
        PROPERTY( Category = "Radio", DisplayName = "Dial Button", Tooltip = "Pawn button that turns the dial (empty: turned by code only)" )
        hashed_string _dialButton{};
        PROPERTY( Category = "Radio", DisplayName = "Stations", Tooltip = "Looping sound events in dial order" )
        vector<hashed_string> _listStation{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _station{ 0 };
    };
} // namespace sw
