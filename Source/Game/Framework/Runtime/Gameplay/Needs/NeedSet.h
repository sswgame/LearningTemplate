/**
 * @file NeedSet.h
 * @brief 한 몸의 욕구 수치 묶음입니다. 정의는 `NeedCatalog`, 값만 여기에 있고 상태 칸이라 세이브 · 리플레이에 실립니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class NeedCatalog;
    struct NeedActionDef;
    struct NeedDef;
    struct NeedLevelDef;

    /** @brief 환경 값 하나(추위 1 도, 어둠 1)입니다. */
    REFLECT()
    struct SW_GAME_API NeedInput
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _name{};
        PROPERTY()
        float32 _value{ 0.0f };
    };

    /** @brief 수치 하나의 지금 값입니다. */
    REFLECT()
    struct SW_GAME_API NeedValue
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        hashed_string _id{};
        PROPERTY( RuntimeState, Min = 0 )
        float32 _value{ 0.0f };
        PROPERTY( RuntimeState, Min = 0 )
        float32 _buffer{ 0.0f };
        PROPERTY( RuntimeState, Min = 0 )
        float32 _sinceLoss{ 0.0f }; ///< 마지막으로 깎인 뒤의 시간 단위(회복 지연)
        PROPERTY( RuntimeState, Min = 0 )
        float32 _maxBonus{ 0.0f }; ///< 표의 최대에 더하는 몸마다의 몫(그릇 · 강화). 상한은 키트의 규칙이 본다
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bExhausted{ SW_FALSE }; ///< `exhaustRecover` 가 있는 수치가 0 에 닿아 잠긴 상태
        /** @brief `advance` 한 걸음 동안 다른 수치의 단계 `Drift` 를 모으는 자리입니다(호출마다 목록을 만들지 않는다). */
        PROPERTY( NoSave )
        float32 _drift{ 0.0f };
    };

    /**
     * @class NeedSet
     * @brief 수치 값들입니다. 시간 · 환경 · 행동이 값을 바꾸고, 단계 · 배율은 값에서 바로 계산합니다.
     */
    REFLECT()
    struct SW_GAME_API NeedSet
    {
        REFLECT_BODY();
        /** @brief 이번 걸음의 환경 값 목록입니다. 없는 이름은 0 입니다. */
        struct SW_GAME_API Environment
        {
            vector<NeedInput> _listInput;

            void    set( const hashed_string& name, float32 value );
            float32 get( const hashed_string& name ) const;
        };

        PROPERTY( RuntimeState )
        vector<NeedValue> _listValue; ///< 표에 적은 순서

        SW_DECLARE_STATE_IO();

        /** @brief 표의 수치로 처음 상태를 만듭니다. */
        void reset( const NeedCatalog& catalog );
        /** @brief 값들이 표의 수치와 맞으면 true 입니다(저장본을 읽은 뒤의 검사). */
        bool isMatching( const NeedCatalog& catalog ) const;

        /**
         * @brief 시간 @p elapsed (표의 시간 단위)를 흘립니다. 환경 압박 · 저절로 주는 속도 · 다른 수치의 단계 `Drift` 로 깎고, 깎이지 않은 동안 지연 뒤에 찹니다.
         */
        void advance( const NeedCatalog& catalog, float32 elapsed, const Environment& environment );
        /**
         * @brief 수치 하나를 @p amount 만큼 바꿉니다. 음수는 여분부터 깎고 회복 지연을 다시 셉니다.
         * @return 값이 실제로 바뀐 양입니다(여분이 막은 몫은 빠진다). 없는 이름이면 0 입니다.
         */
        float32 addValue( const NeedCatalog& catalog, const hashed_string& needID, float32 amount );
        /**
         * @brief 행동 하나를 합니다. 양에는 @p scale 을 곱하고, 음식 나이 @p age 가 `spoilAfter` 를 넘으면 상한 쪽 행동을 합니다.
         * @return 표에 없는 행동이면 false 입니다.
         */
        [[nodiscard]] bool applyAction( const NeedCatalog& catalog, const hashed_string& actionID, float32 scale = 1.0f, float32 age = 0.0f );
        /** @brief 저장본 · 키트의 규칙이 값을 바로 둡니다. 0..최대로 자릅니다. 없는 이름이면 아무것도 하지 않습니다. */
        void setValue( const NeedCatalog& catalog, const hashed_string& needID, float32 value );
        /** @brief 최대에 더하는 몫을 @p bonus (음수는 0)로 둡니다. 늘어난 만큼은 값도 함께 찹니다. */
        void setMaxBonus( const NeedCatalog& catalog, const hashed_string& needID, float32 bonus );
        /** @brief 값을 최대까지 채우고 회복 지연과 탈진을 지웁니다. */
        void refill( const NeedCatalog& catalog, const hashed_string& needID );

        const NeedValue* find( const hashed_string& needID ) const;
        /** @brief 최대(표의 `max` + 몸의 보너스)입니다. 없는 수치면 0 입니다. */
        float32 getMax( const NeedCatalog& catalog, const hashed_string& needID ) const;
        /** @brief 탈진해 잠겨 있으면 true 입니다. 값을 바꾸는 함수는 잠금을 보지 않고, 쓰는 행동을 막는 것은 키트입니다. */
        bool isExhausted( const hashed_string& needID ) const;
        /** @brief 값입니다. 표에 없는 수치면 0 입니다. */
        float32 getValue( const hashed_string& needID ) const;
        float32 getRatio( const NeedCatalog& catalog, const hashed_string& needID ) const;
        /** @brief 가장 낮은 비율입니다. 수치가 없으면 1 입니다. */
        float32 getLowestRatio( const NeedCatalog& catalog ) const;
        /** @brief 지금 값이 든 단계입니다(적은 순서의 첫 단계). 없으면 nullptr 입니다. */
        const NeedLevelDef* findStage( const NeedCatalog& catalog, const hashed_string& needID ) const;
        /** @brief 켜진 단계들의 @p name 배율을 모두 곱합니다. 없으면 1 입니다. */
        float32 computeModifier( const NeedCatalog& catalog, const hashed_string& name ) const;
        /**
         * @brief 지금 @p action 이 도움이 되는 정도입니다(심즈의 자율 행동). 채우는 몫은 부족한 수치일수록 크게, 깎는 몫은 비용으로 셉니다.
         *        상한 음식으로만 나오는 행동은 0 입니다. 0 이하면 하지 않을 행동입니다.
         */
        float32 computeActionScore( const NeedCatalog& catalog, const NeedActionDef& action ) const;

    private:
        NeedValue* findMutable( const hashed_string& needID );
        /** @brief 값을 바꾼 뒤마다 탈진 잠금을 걸고 풉니다. */
        static void updateExhaustedLock( const NeedDef& def, NeedValue& value );
    };
} // namespace sw
