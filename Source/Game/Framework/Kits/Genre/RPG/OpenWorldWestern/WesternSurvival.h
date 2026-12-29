/**
 * @file WesternSurvival.h
 * @brief 플레이어 코어를 다룹니다. 체력, 스태미나, 데드아이 게이지(기반 `RegenGauge`)와 그 코어, 음식, 날씨(기반 `WeatherState` 의 온도)와 옷에 따른 코어 감소,
 *        데드아이(시간 둔화 배율과 표시 개수)를 관리합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Character/Combat/Health/RegenGauge.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedSet.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class ItemCatalog;
    class WeatherState;
    class WesternCatalog;

    /** @brief 플레이어의 코어 종류입니다. */
    ENUM()
    enum class WesternCore : uint8
    {
        Health = 0,
        Stamina,
        SlowAim,
        Count,
    };

    /**
     * @class WesternSurvival
     * @brief 코어는 0..100 입니다. 게임 시간이 흐르면 모든 코어가 줄어듭니다. 체감 온도(날씨 온도 + 옷 보온)가 편한 범위보다 낮으면 체력 코어가,
     *        높으면 스태미나 코어가 벗어난 만큼 더 줄어듭니다. 게이지 회복 속도는 그 코어에 비례합니다. 데드아이는 켜 둔 동안 게이지를 쓰고,
     *        바닥나면 저절로 꺼집니다.
     */
    REFLECT( ReadValidate = validateRead, Abstract )
    class SW_KIT_API WesternSurvival
    {
    public:
        REFLECT_BODY();

        static constexpr float32 kCoreMax = 100.0f; ///< 코어 상한(말도 같은 값을 쓴다)

        /** @brief 표시가 켜 둔 동안 단계의 개수까지만 있는지 봅니다. 단계를 읽은 뒤라야 상한을 아는 칸 사이 검사입니다(칸마다의 범위는 `PROPERTY( Min · Max )`). */
        void validateRead( ValidationContext& context ) const;

        /**
         * @brief 카탈로그의 생존 수치로 시작합니다(대신 쓸 기본 수치는 없다). 게이지 설정이 범위 밖이면 nullopt 를 반환합니다.
         * @param items 음식 · 옷을 찾는 공통 아이템 카탈로그입니다(`WesternFoodFragment` · `WesternClothingFragment`). 빌리므로 이 상태보다 오래 살아야 합니다.
         */
        [[nodiscard]] static optional<WesternSurvival> make( const WesternCatalog& catalog, const ItemCatalog& items );
        /**
         * @brief 시간을 흘립니다.
         * @param deltaTime 실제 초(게이지와 데드아이) @param gameHours 이번에 흐른 게임 시간(코어) @param airTemperature 지금 기온(섭씨)
         */
        void update( GameSeconds frameTime, float32 gameHours, float32 airTemperature );
        /** @brief 날씨의 "temperature" 값을 지역 기본 기온에 더한 기온을 반환합니다(눈 덮인 산, 사막). */
        static float32 computeAirTemperature( const WeatherState& weather, float32 regionBaseTemperature );

        /** @brief 음식을 먹습니다. 모르는 음식이면 false 를 반환합니다. */
        bool eat( const hashed_string& foodID );
        /** @brief 입은 옷을 통째로 바꿉니다. 모르는 옷이 있으면 바꾸지 않고 false 를 반환합니다. */
        [[nodiscard]] bool setClothing( const vector<hashed_string>& listClothing );
        float32            computeWarmth() const;
        float32            computeFeltTemperature( float32 airTemperature ) const { return airTemperature + computeWarmth(); }
        /** @brief 입은 옷 가운데 복면(`WesternClothingFragment::_bMask`)이 있으면 true 입니다. */
        bool isMasked() const;

        /** @brief 데드아이를 켭니다. 이미 켰거나 게이지가 최소량보다 적으면 false 를 반환합니다. */
        [[nodiscard]] bool activateSlowAim();
        void               deactivateSlowAim()
        {
            _bSlowAimActive = SW_FALSE;
            _listMark.clear();
        }
        /** @brief 데드아이로 대상을 표시합니다. 꺼졌거나 단계의 표시 개수를 채웠으면 false 를 반환합니다. */
        [[nodiscard]] bool markTarget( uint64 targetID );
        /** @brief 데드아이 단계를 정합니다. 올리는 쪽(디렉터가 사냥 수로 `WesternCatalog::findSlowAimLevelForHuntCount` 를 물어 올린다)만 부르며, 켜 둔 동안 표시가 새 단계의 개수를 넘지 않도록 내리지 않는다. */
        void  setSlowAimLevel( int32 level ) { _deadEyeLevel = level; }
        int32 getSlowAimLevel() const { return _deadEyeLevel; }
        /** @brief 지금 시간 배율을 반환합니다(데드아이를 켰으면 단계의 배율이고, 아니면 1입니다). */
        float32 getTimeScale() const;
        int32   getMarkLimit() const;
        bool    isSlowAimActive() const { return _bSlowAimActive != SW_FALSE; }

        float32               getCore( WesternCore core ) const;
        void                  setCore( WesternCore core, float32 value );
        RegenGauge&           getGauge( WesternCore core ) { return _arrGauge[static_cast<size_t>( core )]; }
        const RegenGauge&     getGauge( WesternCore core ) const { return _arrGauge[static_cast<size_t>( core )]; }
        const vector<uint64>& getMarks() const { return _listMark; }
        /** @brief 표시한 오브젝트 id 를 아카이브의 표로 옮깁니다. 리플렉션 코덱은 id 를 모르므로 상태를 싣는 쪽이 뒤에 부릅니다. */
        void remapObjectIDs( const StateIO& io );
        /**
         * @brief 입은 옷, 표시한 대상, 게이지 세 개, 코어 세 개, 데드아이 단계, 켜짐 여부를 씁니다. 카탈로그는 싣지 않습니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_REFLECTED_STATE_IO()

    private:
        WesternSurvival( const WesternCatalog& catalog, const ItemCatalog& items, NeedCatalog coreNeeds, const RegenGauge& health, const RegenGauge& stamina, const RegenGauge& slowAim );

    private:
        static constexpr size_t kCoreCount = kEnumCount<WesternCore>;

        PROPERTY( RuntimeState )
        vector<hashed_string> _listClothing{};
        PROPERTY( RuntimeState )
        vector<uint64> _listMark{};
        PROPERTY( Transient )
        NeedCatalog _coreNeeds; ///< 코어 세 개의 욕구 표(시간 단위는 게임 시간). 생존 수치로 짓고 싣지 않는다
        PROPERTY( RuntimeState )
        NeedSet               _needs{}; ///< 코어 값
        const WesternCatalog* _pCatalog;
        const ItemCatalog*    _pItemCatalog; ///< 음식 · 옷 조각
        PROPERTY( RuntimeState, Min = 0 )
        int32 _deadEyeLevel{ 1 };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bSlowAimActive{ SW_FALSE };
        PROPERTY( RuntimeState )
        RegenGauge _arrGauge[kCoreCount]{};
    };
} // namespace sw
