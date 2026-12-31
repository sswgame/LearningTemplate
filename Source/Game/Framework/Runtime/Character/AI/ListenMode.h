/**
 * @file ListenMode.h
 * @brief 소리를 눈으로 보는 듣기 모드(라스트 오브 어스)입니다. 켜고 잠깐 집중하면, 지금 소리를 내는 대상만 벽 너머까지 드러납니다.
 * @details 소리의 크기는 `AIStimulusSourceComponent` 의 소음 반경입니다: 반경(× `_hearingScale`) 안에서 들립니다. 가만히 있는 대상은 드러나지 않습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 듣기 모드 조절 값입니다. */
    REFLECT()
    struct SW_GAME_API ListenModeRules
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Units = s, Tooltip = "Focus time before sounds become visible" )
        Duration _focusTime{ Duration::fromSeconds( 0.4f ) };
        PROPERTY( Min = 0.0, Units = m, Meta = "Shape=None" )
        float32 _maxRange{ 20.0f };
        PROPERTY( Min = 0.0 )
        float32 _hearingScale{ 1.0f };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Movement speed multiplier while listening" )
        float32 _moveSpeedScale{ 0.4f };
    };

    /** @class ListenMode @brief 듣기 모드의 집중 시간입니다. */
    class SW_GAME_API ListenMode
    {
    public:
        /** @brief 소리를 낼 수 있는 대상 하나입니다. */
        struct Source
        {
            float3  _position{};
            float32 _noiseRadius{ 0.0f };
            uint32  _id{ 0 };
        };

        ListenMode();

        /** @brief 한 걸음 듣습니다. 누르고 있지 않으면 집중이 풀립니다. 집중이 찼으면 들리는 대상 id 를 @p outListID 에 담습니다. */
        void update( const ListenModeRules& rules, GameSeconds deltaTime, bool bHeld, const float3& listener, const vector<Source>& listSource,
                     vector<uint32>& outListID );
        /** @brief 집중이 차서 보이는 중이면 true 입니다. */
        bool isFocused() const { return _bFocused != SW_FALSE; }

    private:
        float32 _heldTime;
        uint8   _bFocused;
    };
} // namespace sw
